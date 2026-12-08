#!/usr/bin/env python3
"""Convert Evoke (Minimal Audio) presets into TinyVoice Spectral presets, for your own use.

    python scripts/import_evoke.py [presets_folder] [out_folder] [--fit fit.json]

  presets_folder  Evoke's preset library (default: C:/ProgramData/Minimal/Evoke/Presets, or $EVOKE_PRESETS).
  out_folder      default build/evoke_presets (gitignored). One folder per Evoke category, each a Spectral bank.
                  Install on the Move with scripts/deploy_evoke_presets.sh.
  --fit           per-preset corrections measured against the plugin itself: {"<folder>/<name>": {...}}.

An Evoke preset is XML: every parameter as <ID unmapped_value="0..1" .../>, settings that are not parameters as
attributes of <..Node_..> elements (the oscillator mode, the scale, a 30-band EQ), and modulation wires
(<Connection>) whose depth is the destination node's <Param>ModAmount<k>. Each preset becomes one file in the
My Presets shape ({"name", "module", "version", "state"}) whose state is Spectral's own controls plus its four
voices ("sp_voices") and the EQ ("sp_eq").

Movement carries over as "sp_mod": the LFOs, drawn curves and envelope followers of the six modulation slots, and the
macros they drive, routed onto the controls Spectral has (Shape, Color, Formant, Resolution, Tilt, Width, Blur, Breath,
Mix, Detune, Pitch, the EQ's Shift and Scale, and each voice's Weight, Pan, Octave and Interval). What does not carry
over: the effects rack, and movement of anything else (it says which). These are YOUR presets, converted from YOUR
Evoke install: they stay on your machine and your Move. Never commit or ship them (build/ is ignored).
"""
import json, math, os, re, shutil, sys
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_SRC = os.environ.get("EVOKE_PRESETS", r"C:\ProgramData\Minimal\Evoke\Presets")

CATEGORY = re.compile(r"^\d - ")      # the factory folders ("1 - Lead" .. "8 - Core"); anything else is "User"

# OscillatorMode -> Spectral's Character
CHARACTERS = {1: "Unison", 2: "Poly-Sync", 3: "Pulsar", 4: "Choral", 5: "Vocoid", 6: "Harmonic", 7: "Droid",
              8: "Mecha", 9: "Oracle", 10: "Contour", 11: "Corrupt", 12: "Static", 13: "Liquid", 14: "Alloy",
              15: "Data"}
KEYS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
SCALES = {"Major": (0, 2, 4, 5, 7, 9, 11), "Minor": (0, 2, 3, 5, 7, 8, 10), "Pentatonic": (0, 2, 4, 7, 9)}
FREEZE_RATE = [(1 / 16, "1/16"), (1 / 8, "1/8"), (1 / 4, "1/4"), (1 / 2, "1/2"), (1.0, "1/1")]
# the modulators' synced rates (the plugin's list, read back): bars of 4/4 per cycle, index = round(27 u)
SYNC_BARS = [32, 16, 12, 8, 6, 4, 3, 2, 1.5, 1, 3 / 4, 2 / 3, 1 / 2, 3 / 8, 1 / 3, 1 / 4, 3 / 16, 1 / 6, 1 / 8, 3 / 32, 1 / 12,
             1 / 16, 3 / 64, 1 / 24, 1 / 32, 3 / 128, 1 / 48, 1 / 64]
SLOT_KINDS = ["MorphingLFO", "ClickableEnvelope", "EnvelopeFollower"]
SP_MOD_SRC, SP_MOD_ROUTES, CURVE_N = 8, 24, 64          # Spectral's limits (spectral.h)
CORE_NODES = ("CarrierProcessor", "ModulatorProcessor", "LPCVocoder", "VocoderOutput", "PitchDetection", "ModulatorInput")

CARRIER = "MKUCarrierProcessorNode_Main"
PITCH = "MKUPitchDetectionNode_Main"
INPUT = "MKUModulatorInputNode_Main"
MODPROC = "MKUModulatorProcessorNode_Main"
LPC = "MKULPCVocoderNode_Main"
OUTPUT = "MKUVocoderOutputNode_Main"


def clamp(v, lo=0.0, hi=1.0):
    return max(lo, min(hi, v))


def num(v):
    r = round(v, 4)
    return int(r) if r == int(r) else r


class Preset:
    """One preset file: parameter values (0..1), what is wired to what, and which modulators run.

    Each of the six modulation slots holds an LFO, a curve and a follower, but only the one its group's ActiveSlot names
    (0, 1, 2) runs: wires from the other two do nothing. A macro is moving when a running slot source drives it."""

    def __init__(self, path):
        self.root = ET.parse(path).getroot()
        self.params, self.attrs, self.wires, self.groups = {}, {}, {}, {}
        for e in self.root.iter():
            if e.get("unmapped_value") is not None:
                self.params.setdefault(e.tag, float(e.get("unmapped_value")))
            elif e.tag.startswith("MKU") and e.attrib:
                self.attrs.setdefault(e.tag, {}).update({k: v for k, v in e.attrib.items() if k not in self.attrs.get(e.tag, {})})
        for g in self.root.iter("Processor_Group_States"):
            for e in g:
                self.groups[e.tag] = e.attrib
        for c in self.root.iter("Connection"):
            m = re.match(r"(.+)ModIn(\d+)$", c.get("DestinationChannel") or "")
            if m:
                self.wires.setdefault((c.get("DestinationNode"), m.group(1)), []).append((c.get("SourceNode"), int(m.group(2))))

    def attr(self, node, name, default="0"):
        return self.attrs.get(node, {}).get(name, default)

    def u(self, node, name, default=0.0):
        return self.params.get("%s_%s" % (node, name), default)

    def slot_kind(self, source):
        """0 LFO, 1 curve, 2 follower for a running slot source, else None."""
        m = re.match(r"MKUSynth(MorphingLFO|ClickableEnvelope|EnvelopeFollower)Node_(Mod_Slot_\d)$", source)
        if not m:
            return None
        kind = SLOT_KINDS.index(m.group(1))
        g = self.groups.get(m.group(2), {})
        return kind if g.get("Bypassed", "0") != "1" and int(g.get("ActiveSlot", "0")) == kind else None

    def inputs(self, node, name):
        """[(source, amount, bipolar)] of the wires into a parameter that act"""
        a = self.attrs.get(node, {})
        out = []
        for source, k in self.wires.get((node, name), []):
            amount = float(a.get("%sModAmount%d" % (name, k), 0.0))
            if amount == 0.0 or a.get("%sModBypass%d" % (name, k), "0") == "1":
                continue
            if "MKUMacroNode_" in source or self.slot_kind(source) is not None:
                out.append((source, amount, a.get("%sModBiPolar%d" % (name, k), "0") == "1"))
        return out

    def moving(self, source):
        if "MKUMacroNode_" not in source:
            return self.slot_kind(source) is not None
        return any(self.slot_kind(s) is not None for s, _, _ in self.inputs(source, "Macro"))

    def value(self, node, name, default=0.0, depth=0):
        """The parameter's 0..1 value with what does not move added (macros that nothing moves)."""
        u = self.u(node, name, default)
        for source, amount, bip in self.inputs(node, name):
            if "MKUMacroNode_" in source and depth < 2 and not self.moving(source):
                s = self.value(source, "Macro", 0.0, depth + 1)
                u += amount * (2 * s - 1 if bip else s)
        return clamp(u)

    def moves(self, node, name):
        """[(source, amount, bipolar)] of the moving wires into a parameter"""
        return [w for w in self.inputs(node, name) if self.moving(w[0])]


def curve_table(p, node, n=CURVE_N):
    """A drawn curve as n values over one cycle: quadratic segments from end point to end point (the next segment's
    control point between), the output 1 - y (y is drawn from the top, as measured)."""
    a = p.attrs.get(node, {})
    pts = []
    for i in range(int(a.get("NUM_CURVES", "0"))):
        f = lambda k: float(a.get("%s_%d" % (k, i), "0"))
        pts.append((f("END_POINT_X"), f("END_POINT_Y"), f("CONTROL_POINT_X"), f("CONTROL_POINT_Y")))
    if len(pts) < 2:
        return [0] * n
    out = []
    for g in range(n):
        x = min(g / n + 1e-6, 1.0)
        y = 1.0 - pts[-1][1]
        for (x0, y0, _, _), (x1, y1, cx, cy) in zip(pts, pts[1:]):
            if x0 <= x < x1 or (x1 <= x0 and abs(x - x0) < 1e-9):
                cx = clamp(cx, min(x0, x1), max(x0, x1))
                lo, hi = 0.0, 1.0
                for _ in range(40):                       # X(s) = x: X is monotonic with the control between the ends
                    s = (lo + hi) / 2
                    if (1 - s) ** 2 * x0 + 2 * s * (1 - s) * cx + s * s * x1 < x:
                        lo = s
                    else:
                        hi = s
                s = (lo + hi) / 2
                y = 1.0 - ((1 - s) ** 2 * y0 + 2 * s * (1 - s) * cy + s * s * y1)
                break
        out.append(int(round(255 * clamp(y))))
    return out


class Movement:
    """The preset's moving modulators as Spectral's sp_mod: sources (made as routes need them) and routes."""

    def __init__(self, p, warn):
        self.p, self.warn = p, warn
        self.src, self.index, self.routes = [], {}, []

    def rate(self, node, synced):
        u = self.p.u(node, "Rate", 9 / 27)
        if synced:
            return 4.0 * SYNC_BARS[int(round(clamp(u) * (len(SYNC_BARS) - 1)))]       # beats per cycle
        return -max(0.01, 40.0 * (1024.0 ** u - 1.0) / 1023.0)                           # -Hz

    def source(self, node):
        if node in self.index:
            return self.index[node]
        if len(self.src) >= SP_MOD_SRC:
            return None
        p = self.p
        i = len(self.src)
        self.index[node] = i
        if "MKUMacroNode_" in node:
            self.src.append("M,%s" % num(round(p.value(node, "Macro"), 4)))
            for s, amount, bip in p.moves(node, "Macro"):
                if "MKUMacroNode_" not in s:
                    self.route(s, "s%d" % i, amount, bip)
            return i
        kind = p.slot_kind(node)
        synced = p.attr(node, "RateCurrentMapping", "1") == "1"
        if kind == 0:
            shape = int(min(3, math.floor(3 * p.value(node, "Shape") + 0.5)))
            self.src.append("L,%s,%s,%d,%s" % (num(round(self.rate(node, synced), 6)), num(round(2 * p.value(node, "Level", 1.0) - 1, 4)),
                                                shape, num(round(p.value(node, "Randomize"), 4))))
        elif kind == 1:
            self.src.append("C,%s,%s,%s" % (num(round(self.rate(node, synced), 6)), num(round(2 * p.value(node, "Level", 1.0) - 1, 4)),
                                             "".join("%02x" % v for v in curve_table(p, node))))
        else:
            def seconds(name, mapping):
                uu = p.u(node, name, 0.25)
                if p.attr(node, mapping, "0") == "1":                      # synced: at 120 bpm
                    return 2.0 * SYNC_BARS[int(round(clamp(uu) * (len(SYNC_BARS) - 1)))]
                return 32.0 * uu ** 4
            self.src.append("F,%s,%s,%s,%d" % (num(round(seconds("Attack", "AttackCurrentMapping"), 5)),
                                                num(round(seconds("Release", "ReleaseCurrentMapping"), 5)),
                                                num(round(2 * p.value(node, "Level", 0.5), 4)),
                                                1 if p.attr(node, "InvertLevel") == "1" else 0))
        return i

    def route(self, source, dst, amount, bip):
        i = self.source(source)
        if i is None or len(self.routes) >= SP_MOD_ROUTES:
            self.warn.append("more movement than Spectral holds: some left out")
            return
        self.routes.append("R,%d,%s,%s,%d" % (i, dst, num(round(amount, 5)), int(bip)))

    def control(self, node, name, dst, slope):
        for s, amount, bip in self.p.moves(node, name):
            self.route(s, dst, amount * slope, bip)

    def text(self, eq_record=None):
        rec = self.src + self.routes + ([eq_record] if eq_record else [])
        return ";".join(rec) if self.routes else ""


def scale_of(p, warn):
    notes = [p.attr(PITCH, "NoteActive%d" % i, "1") == "1" for i in range(12)]    # index 0 = C
    if all(notes) or not any(notes):
        return 0, "Chromatic"
    root = int(p.attr(PITCH, "ScaleRoot", "0")) % 12
    on = {i for i in range(12) if notes[i]}
    for r in [root] + [r for r in range(12) if r != root]:
        for name, steps in SCALES.items():
            if on == {(r + s) % 12 for s in steps}:
                return r, name
    best = max(((r, n) for r in range(12) for n in SCALES),
               key=lambda q: -len(on ^ {(q[0] + s) % 12 for s in SCALES[q[1]]}) + (0.5 if q[0] == root else 0.0))
    warn.append("its own scale; nearest is %s %s" % (KEYS[best[0]], best[1]))
    return best


UP, DOWN = [0, 2, 4, 5, 7, 9, 11, 12], [0, 1, 3, 5, 7, 8, 10, 12]


def steps_to_st(x):
    """The plugin's intervals count steps of a major scale (down it below the root), linearly between steps (measured)."""
    k = DOWN if x < 0 else UP
    a = abs(x)
    o = int(a // 7)
    r = a - 7 * o
    i = min(int(r), 6)
    st = 12 * o + k[i] + (k[i + 1] - k[i]) * (r - i)
    return -st if x < 0 else st


def voices_of(p, mv):
    """Spectral's voice list and the moving parts of each (an LFO on a voice's Weight keeps a silent voice)."""
    out = []
    for n in range(1, 5):
        if p.attr(CARRIER, "Osc%dEnabled" % n, "1" if n == 1 else "0") != "1":
            continue
        weight = 2.0 * p.value(CARRIER, "Osc%dWeight" % n, 0.5)
        if weight < 0.005 and not p.moves(CARRIER, "Osc%dWeight" % n):
            continue
        k = len(out) + 1
        for name, dst, slope in (("Weight", "lvl", 2.0), ("Pan", "pan", 2.0), ("OctaveTune", "oct", 4.0), ("Interval", "int", 14.0)):
            mv.control(CARRIER, "Osc%d%s" % (n, name), "v%d%s" % (k, dst), slope)
        out.append((round(steps_to_st(14.0 * p.value(CARRIER, "Osc%dInterval" % n, 0.5) - 7.0)),
                    round(4.0 * p.value(CARRIER, "Osc%dOctaveTune" % n, 0.5) - 2.0),
                    num(round(weight, 3)),
                    num(round(2.0 * p.value(CARRIER, "Osc%dPan" % n, 0.5) - 1.0, 2)),
                    1 if p.attr(CARRIER, "Osc%dFixedTuningActive" % n) == "1" else 0))
    return out


def eq_of(p, mv):
    """(static EQ in dB after Scale and Shift, or the sp_mod E record when Scale / Shift move)"""
    if p.attr(MODPROC, "VocoderEqActive", "1") != "1":
        return [], None
    bands = [float(p.attr(MODPROC, "EqBand%d" % i, "0")) for i in range(30)]
    if not any(bands):
        return [], None
    scale = 2.0 * p.value(MODPROC, "Mod_EqScale", 0.5)
    shift = 2.0 * p.value(MODPROC, "Mod_EqOffset", 0.5) - 1.0                 # +-1 = +-15 bands, up when positive
    if p.moves(MODPROC, "Mod_EqScale") or p.moves(MODPROC, "Mod_EqOffset"):
        mv.control(MODPROC, "Mod_EqOffset", "eqoff", 2.0)
        mv.control(MODPROC, "Mod_EqScale", "eqscale", 2.0)
        return [], "E,%s,%s,%s" % (num(round(shift, 4)), num(round(scale, 4)), ",".join("%g" % round(b, 1) for b in bands))
    out = []
    for i in range(30):
        x = clamp(i - 15.0 * shift, 0.0, 29.0)
        j = min(int(x), 28)
        v = bands[j] + (bands[j + 1] - bands[j]) * (x - j)
        out.append(clamp(v * scale, -24.0, 24.0))
    return out, None


def eq_text(db):
    db = [round(v, 1) for v in db]
    while db and db[-1] == 0:
        db.pop()
    return ",".join("%g" % (v + 0.0) for v in db)


def freeze_of(p, warn):
    # a freeze that only an LFO or an envelope switches on is left off: held for good it would be a drone
    if p.value(INPUT, "Freeze") < 0.5:
        return "Off"
    if p.attr(INPUT, "FreezeMode", "0") != "1":
        return "Hold"
    if p.attr(INPUT, "FreezeRateCurrentMapping", "1") != "1":
        warn.append("freeze rate in ms; 1/8 used")
        return "1/8"
    # the synced list: 12 = 1/8, 18 = 1/2, 21 = 1 bar (read back from the plugin): three entries per doubling
    idx = round(6 + 21 * p.value(INPUT, "FreezeRate", 2 / 7))
    beats = 0.125 * 2 ** ((idx - 12) / 3.0)
    return min(FREEZE_RATE, key=lambda r: abs(math.log2(r[0] / beats)))[1]


# the controls that move: (node, parameter, sp_mod control, units per 0..1)
MOVING = [(CARRIER, "OscillatorShape", "shape", 1.0), (CARRIER, "OscillatorColor", "color", 1.0),
          (MODPROC, "Mod_FormantShift", "formant", 24.0), (LPC, "LPCResolution", "res", 1.0),
          (MODPROC, "Mod_TiltDB", "tilt", 48.0 / 31.0), (CARRIER, "OscillatorWidth", "width", 1.0),
          (CARRIER, "ModLPCBlur", "blur", 1.0), (CARRIER, "UnvoicedAmount", "breath", 1.0),
          (OUTPUT, "GlobalDryWet", "mix", 1.0), (CARRIER, "OscillatorDrift", "detune", 1.0),
          (CARRIER, "OscillatorIntervalShift", "pitch", 28.0)]


def convert(path, dyn=None):
    """-> (state dict, static EQ bands in dB, warnings). (dyn: unused, kept for older callers.)"""
    p = Preset(path)
    warn = []
    mv = Movement(p, warn)
    root, scale = scale_of(p, warn)
    st = {"engine": "Spectral"}
    st["sp_character"] = CHARACTERS.get(int(p.attr(CARRIER, "OscillatorMode", "1")), "Unison")
    st["sp_shape"] = num(p.value(CARRIER, "OscillatorShape"))
    st["sp_color"] = num(p.value(CARRIER, "OscillatorColor", 0.5))
    st["sp_formant"] = num(round(24.0 * p.value(MODPROC, "Mod_FormantShift", 0.5) - 12.0, 1))
    st["sp_resolution"] = num(p.value(LPC, "LPCResolution", 1.0))
    voices = voices_of(p, mv)
    st["sp_harmony"] = "Preset" if voices else "Off"
    st["sp_freeze"] = freeze_of(p, warn)
    st["sp_mix"] = num(p.value(OUTPUT, "GlobalDryWet", 1.0))
    st["sp_root"] = KEYS[root]
    st["sp_scale"] = scale
    st["sp_retune"] = num(p.value(PITCH, "RetuneAmount", 1.0))
    st["sp_speed"] = num(round(clamp((250.0 / 15.0) * (16.0 ** (1.0 - p.value(PITCH, "RetuneSpeed", 0.5)) - 1.0), 0.0, 250.0)))
    st["sp_tilt"] = num(round(clamp((48.0 * p.value(MODPROC, "Mod_TiltDB", 0.5) - 24.0) / 31.0, -1.0, 1.0), 2))
    st["sp_breath"] = num(p.value(CARRIER, "UnvoicedAmount", 1.0))
    st["sp_width"] = num(p.value(CARRIER, "OscillatorWidth", 0.5))
    st["sp_detune"] = num(p.value(CARRIER, "OscillatorDrift"))
    st["sp_pitch"] = num(round(clamp(steps_to_st(28.0 * p.value(CARRIER, "OscillatorIntervalShift", 0.5) - 14.0), -24.0, 24.0), 1))
    st["sp_blur"] = num(p.value(CARRIER, "ModLPCBlur"))
    el = p.root.find(".//" + OUTPUT + "_OutputGain")
    st["sp_volume"] = num(round(clamp(float(el.get("mapped_value", 0.0)) if el is not None else 0.0, -24.0, 12.0) * 2) / 2)
    if voices:
        st["sp_voices"] = ";".join(",".join(str(v) for v in voice) for voice in voices)
    for node, name, dst, slope in MOVING:
        mv.control(node, name, dst, slope)
    eq, eq_record = eq_of(p, mv)
    if eq_text(eq):
        st["sp_eq"] = eq_text(eq)
    text = mv.text(eq_record)
    if text:
        st["sp_mod"] = text
    left = sorted({name for (node, name), _ in p.wires.items() if node.replace("MKU", "").replace("Node_Main", "") in CORE_NODES
                   and p.moves(node, name) and name not in {m[1] for m in MOVING} and not re.match(r"Osc\d|Mod_Eq", name)})
    if left:
        warn.append("movement not carried on %s" % ", ".join(left))
    if mv.routes:
        warn.append("moving: %d sources, %d routes" % (len(mv.src), len(mv.routes)))
    return st, eq, warn


def presets(src):
    """(category, name, path) for every preset under src."""
    out = []
    for d, _, fs in os.walk(src):
        rel = os.path.relpath(d, src).replace(os.sep, "/").split("/")[0]
        cat = rel if CATEGORY.match(rel) else "User"
        out += [(cat, os.path.splitext(f)[0], os.path.join(d, f)) for f in fs if f.lower().endswith(".xml")]
    return sorted(out, key=lambda q: (q[0], q[1].lower(), q[2]))


def document(name, state):
    return json.dumps({"name": name, "module": "tinyvoice", "version": 1, "state": state}, separators=(",", ":"))


def main():
    args = sys.argv[1:]
    fit = {}
    if "--fit" in args:
        i = args.index("--fit")
        fit = json.load(open(args[i + 1], encoding="utf-8"))
        del args[i:i + 2]
    src = args[0] if args else DEFAULT_SRC
    out = args[1] if len(args) > 1 else os.path.join(ROOT, "build", "evoke_presets")
    if not os.path.isdir(src):
        sys.exit("no preset folder at %s (pass it as the first argument)" % src)
    found = presets(src)
    if not found:
        sys.exit("no *.xml presets under %s" % src)
    if os.path.isdir(out):                             # a fresh set: no stale files from an earlier run
        for d in os.listdir(out):
            full = os.path.join(out, d)
            if os.path.isdir(full) and (CATEGORY.match(d) or d == "User"):
                shutil.rmtree(full)
    taken, count, moving, bad, fitted = set(), {}, 0, 0, 0
    for cat, name, path in found:
        f = fit.get("%s/%s" % (cat, name), {})
        try:
            st, _, warn = convert(path)
        except (ET.ParseError, ValueError, KeyError) as e:
            print("skipped %s: %s" % (path, e))
            bad += 1
            continue
        st.update(f.get("state", {}))
        fitted += bool(f)
        moving += any(w.startswith("moving") for w in warn)
        clean = re.sub(r"[^A-Za-z0-9 ._()&+'-]", "_", name).strip()[:60] or "preset"
        base, n = clean, 2
        while (cat, clean.lower()) in taken:
            clean, n = "%s (%d)" % (base, n), n + 1
        taken.add((cat, clean.lower()))
        os.makedirs(os.path.join(out, cat), exist_ok=True)
        with open(os.path.join(out, cat, clean + ".json"), "w", encoding="utf-8", newline="") as fh:
            fh.write(document(clean, st))
        count[cat] = count.get(cat, 0) + 1
    for cat in sorted(count):
        print("%4d  %s" % (count[cat], cat))
    print("wrote %d presets to %s (%d with movement, %d with measured corrections, %d skipped)"
          % (sum(count.values()), out, moving, fitted, bad))


if __name__ == "__main__":
    main()
