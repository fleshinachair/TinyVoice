/* Copyright (c) 2026 Mathew Taylor — Licensed under GPL-3.0-only */
/*
 * TinyVoice engine interface (host-independent).
 *
 * This header knows nothing about Schwung. src/dsp/plugin.c adapts it to the
 * audio_fx_api_v2 ABI, and tests/ links it directly.
 *
 * Realtime contract (Schwung runs every entry point on the SPI audio callback,
 * ~2.3 ms per 128-frame block): after dsp_init() nothing here may allocate,
 * lock, or do I/O. All buffers are sized in dsp_init().
 */
#ifndef TINYVOICE_DSP_H
#define TINYVOICE_DSP_H

#include <stddef.h>
#include <stdint.h>
#include "hm_params.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VT_SAMPLE_RATE   44100
#define VT_MAX_VOICES    4
#define VT_NUM_BANDS     16
#define VT_MAX_BLOCK     512     /* upper bound on frames per call; Move uses 128 */
#define VT_INPUT_HPF_HZ  120.0f  /* mic pre-conditioning: 1-pole high-pass on the whole input */
#define VT_GATE_MIN_DB   (-60)   /* Gate: option 0 is Auto, option i (1..21) is -60 + 3 (i - 1) dB */
#define VT_GATE_STEP_DB  3
#define VT_GATE_OPTS     22

/* The number of Resynth params (the X-macro list in hm_params.h, counted). */
#define VT_HM_X_ONE(...) + 1
#define VT_HM_COUNT (0 HM_PARAM_LIST(VT_HM_X_ONE))

/* Parameter ids. Order matches module.json chain_params (which then adds three
 * read-only readouts). The order is not the page layout: that is VOICE, PITCH,
 * and MORE in scripts/gen_module_json.py. (Delay, Feedback and Reverb
 * were removed on 2026-10-11: a set saved with them ignores those keys.) char1/char2/mod are 0..1 macros
 * whose meaning (and served knob name) depends on the mode. */
typedef enum {
    VT_P_MODE = 0,    /* enum  the 11 modes below, then Morph and Double */
    VT_P_KEY,           /* enum  C..B: the key, set by hand (Move does not share its project key) */
    VT_P_SCALE,         /* enum  Chromatic, Major, Minor, Pentatonic, Dorian */
    VT_P_RETUNE,        /* ms 0..500, 0 = instant hard snap */
    VT_P_CHAR1,         /* macro 1 */
    VT_P_CHAR2,         /* macro 2 */
    VT_P_GATE,          /* enum  Auto, -60 dB .. 0 dB: Auto is the automatic front end (input
                         *       AGC + its own gate, Robot drone/AGC, scale chords with no pads in
                         *       Chords/Prism); a dB value is Auto Off with that manual threshold.
                         *       Steps of 3 dB. The old "auto" key is still accepted (dsp.c). */
    VT_P_MIX,          /* 0..1 wet/dry */
    VT_P_GAIN,          /* dB -12..+12 output level (soft-limited) */
    VT_P_SPREAD,        /* 0..1 stereo width (ADT chorus; Chords also pans its voices) */
    VT_P_TONE,          /* 0..1 lowpass on the wet signal, 1 = open */
    VT_P_GLIDE,         /* ms 0..500 portamento between pad notes / carrier notes */
    VT_P_MOD,           /* macro 3 (contextual modulation) */
    VT_P_FREEZE_LEN,    /* enum  Free, 1 Bar, 2 Bars, 4 Bars: Rec stops itself after that many bars */
    VT_P_BEAUTY,        /* 0..1 per-mode polish (stereo, detune, air, warmth); 0 = the dry engine */
    VT_P_LATCH,         /* enum  Off, On: Robot/Chords/Prism keep the last pad chord after release */
    VT_P_CHAR4,         /* macro 4 (the VOICE page's knob 5): per mode, a new control or an alias of an old param */
    VT_P_CHAR5,         /* macro 5 (knob 6) */
    /* Engine switch and the Voice FX page (its own params, so the vocoder side's
     * settings are never touched by it). Hidden from the Vocoder layout and
     * the other way round by the ui_hierarchy's `modes` (mode_param = engine). */
    VT_P_ENGINE,        /* enum  Vocoder, VoiceFX: the module's two personalities */
    VT_P_VF_VOWEL,      /* 0..1  A E I O U sweep */
    VT_P_VF_TRACT,      /* 0..1  formant scale (gender / throat), 0.5 = natural */
    VT_P_VF_PEAK,       /* 0..1  formant Q */
    VT_P_VF_CHOIR,      /* 0..1  L/R formant detune and stereo spread */
    VT_P_VF_BREATH,     /* 0..1  noise through the formants + consonant air */
    VT_P_VF_ATTACK,     /* 0..1  onset swell */
    VT_P_VF_RELEASE,    /* 0..1  how long the vowel rings on */
    VT_P_VF_MIX,        /* 0..1  Mix/Drive: wet/dry up to 0.7, then all wet with the drive climbing */
    VT_P_VF_PRESET,     /* index into the Voice FX bank (presets.c); writing it loads that preset into the
                         * eight knobs above. Transient: a saved state holds the knob values, not the preset. */
    VT_P_RS_BANK,       /* 0..25: which bank the Presets page lists (transient); the engine's own list (rsbank.h), then yours */
    VT_P_RS_PRESET,     /* index into the Resynth bank (rsbank.c: the Resynth presets in Schwung's preset folder,
                         * loaded off the audio thread); writing it loads that preset. Transient, like vf_preset. */
    /* The Resynth personality (src/dsp/hm.c): one param per Humanoid control, key "hm_" + its preset id,
     * in hm_param order (src/dsp/hm_params.h), then the Move-side tuning and wave choice. */
    VT_P_HM_FIRST,
    VT_P_HM_LAST = VT_P_HM_FIRST + VT_HM_COUNT - 1,
    VT_P_HM_KEY,        /* enum  C..B: the root the Scale is built on */
    VT_P_HM_SCALE,      /* enum  Major, Minor, Chromatic, Custom (Custom = hm_mask, a preset's own notes) */
    VT_P_HM_MASK,       /* 0..4095 the 12-note mask (bit pc), used when Scale is Custom */
    VT_P_HM_HOLD,       /* enum  Off, On: Hold Scale. On = loading a preset leaves Key, Scale and Notes as they are */
    VT_P_HM_LEVEL,      /* enum  Off, On: Auto Level, the output leveller (every preset at one loudness) */
    VT_P_HM_IDLE,       /* enum  Tune, Silent: MIDI mode with no pad held (Tune = keep correcting to the scale) */
    VT_P_HM_VGATE,      /* -72..-24 dB: Mic Gate, the voice gate's threshold on the raw input in Resynth (-42 = the vocoder's Auto) */
    VT_P_HM_WAVE,       /* enum  Saw, Square, Triangle, Sine, Preset (Preset = the cycle in hm_wt) */
    /* The Mangler personality (src/dsp/mangle.c, modelled on the reference): its controls in the reference's units.
     * The chord slots are not params: "mg_chords" in a saved state (text, see mangle.h). */
    VT_P_MG_FIRST,
    VT_P_MG_SHIFT = VT_P_MG_FIRST,   /* enum  Granular, Formant, Vocode: the shifter core */
    VT_P_MG_PITCH,      /* -48..+24 st */
    VT_P_MG_FORMANT,    /* -24..+24 st (Formant and Vocode) */
    VT_P_MG_VOICES,     /* 1..8 unison voices per note */
    VT_P_MG_DETUNE,     /* 0..12 st: Pitch Spread over the unison voices */
    VT_P_MG_TIME,       /* 0..1000 ms: Time Spread over the unison voices */
    VT_P_MG_GRAIN,      /* 1..100 Hz: Granular's grain rate */
    VT_P_MG_MIX,        /* 0..1 dry/wet (the reference's law) */
    VT_P_MG_NOTES,      /* enum  Normal, Pads, Chord: where the voices' notes come from */
    VT_P_MG_CHORD,      /* enum  1..8: the chord slot (Notes = Chord) */
    VT_P_MG_MONO,       /* enum  Off, On: Pads plays only the newest pad */
    VT_P_MG_FIX,        /* enum  Off, On: Formant Fix (formants stay put when the pitch moves) */
    VT_P_MG_SNAP,       /* enum  Off, On: Pitch rounds to a semitone */
    VT_P_MG_SCATTER,    /* enum  Spread, Jitter: the pitch spread fixed, or random per grain */
    VT_P_MG_SMEAR,      /* enum  Spread, Jitter: the time spread fixed, or random per grain */
    VT_P_MG_WIDE,       /* enum  Off, On: pan the voices across the field */
    VT_P_MG_GJITTER,    /* enum  Off, On: Granular's grains get random lengths */
    VT_P_MG_FILTER,     /* enum  Off, On: band-pass on the wet */
    VT_P_MG_FREQ,       /* 20..20000 Hz */
    VT_P_MG_WIDTH,      /* 0.1..10 octaves */
    VT_P_MG_VOLUME,     /* -24..+12 dB */
    VT_P_MG_LAST = VT_P_MG_VOLUME,
    /* The Spectral personality (src/dsp/spectral.c, modelled on a reference): an LPC vocoder with a synth carrier. */
    VT_P_SP_FIRST,
    VT_P_SP_CHAR = VT_P_SP_FIRST,    /* enum  the 15 Characters (spectral.h, the reference manual's order) */
    VT_P_SP_SHAPE,      /* 0..1  the Character's first macro */
    VT_P_SP_COLOR,      /* 0..1  its second */
    VT_P_SP_FORMANT,    /* -24..+24 st: the envelope moved, the pitch kept */
    VT_P_SP_RES,        /* 0..1  Resolution: the order of the envelope's fit (smooth synth .. the voice's detail) */
    VT_P_SP_HARMONY,    /* enum  Off, Octave, 5th, Oct+5th, Maj Triad, Min Triad, 7th, MIDI Pads */
    VT_P_SP_FREEZE,     /* enum  Off, Hold, 1/4, 1/8, 1/16: the envelope and pitch held, or re-taken on the beat */
    VT_P_SP_MIX,        /* 0..1  dry / wet */
    VT_P_SP_ROOT,       /* enum  C..B */
    VT_P_SP_SCALE,      /* enum  Chromatic, Major, Minor, Pentatonic, Dorian (cher's scales) */
    VT_P_SP_RETUNE,     /* 0..1  how much of the distance to the scale note is removed */
    VT_P_SP_SPEED,      /* 0..250 ms: how fast */
    VT_P_SP_TILT,       /* -1..1 Sculpt: the envelope tilted about 1 kHz */
    VT_P_SP_BREATH,     /* 0..1  noise for the unvoiced parts */
    VT_P_SP_WIDTH,      /* 0..1  stereo width of the carrier */
    VT_P_SP_DETUNE,     /* 0..1  per-voice pitch drift */
    VT_P_SP_PITCH,      /* -24..+24 st */
    VT_P_SP_BLUR,       /* 0..1  the envelope smoothed over time (1 = held) */
    VT_P_SP_VOLUME,     /* -24..+12 dB */
    VT_P_SP_LAST = VT_P_SP_VOLUME,
    /* Performance toggles (knobs on MORE), not saved in "state" */
    VT_P_FREEZE,        /* enum  Off, On: Loop - play the kept Freeze take instead of the live input (never records) */
    VT_P_FREEZE_REC,    /* enum  Off, Rec: Rec - record a new take into the spare buffer (freeze.h; never plays) */
    VT_P_FREEZE_SAVE,   /* enum  Off, Save, Saved, Failed: Save - write the processed loop to a WAV (loopsave.h); Saved / Failed are shown for 2 s */
    VT_P_DEMO,          /* enum  Off, On: built-in sung phrase, modes advance every 4 bars */
    VT_P_COUNT
} vt_param_id;

/*
 * Modes, in the order of the Mode knob: the vocoder and carrier modes first
 * (Robot, Snap, Chords, Prism, Tape, Nightcall), then the voice transformers
 * (Scream, Dalek, HardTune, Harmony, Walkie). Morph and Double are the two
 * older PSOLA modes: still here, after the roster.
 *
 * The VOICE page is Mode, five contextual knobs (char1 char2 mod char4 char5),
 * Mix, Level (gain). The five are named per mode (k_macro_names in dsp.c):
 *   Robot     Shift Noise Ensemble          Beauty* Glide*
 *   Snap      Formant Sensitivity Vibrato   Retune* Beauty*
 *   Chords    Level Voicing Humanize        Retune* Beauty*
 *   Prism     Voicing Warmth Humanize       Refract Shimmer
 *   Tape      Drop Flutter Saturate         Tone* Hiss
 *   Nightcall Formant Breath Rasp           Duty Cavity
 *   Scream    Pitch Throat Grit             Narrow Line
 *   Dalek     Shift Ring Metal              Drive Width
 *   HardTune  Amount Formant Vibrato        Glide* Sens
 *   Harmony   Lead Stack Detune             Grain Micro
 *   Walkie    Peak Drive Static             Squelch Band
 *   Morph     Throat Drive Wobble           Retune* Glide*
 *   Double    Detune Width Drift            Retune* Glide*
 * (* an alias of the param of that name: the same value, read and written
 * from either knob; see slot_alias in dsp.c.)
 */
typedef enum {
    VT_MODE_ROBOT = 0, VT_MODE_SNAP, VT_MODE_CHORDS, VT_MODE_PRISM, VT_MODE_TAPE, VT_MODE_NIGHTCALL,
    VT_MODE_SCREAM, VT_MODE_DALEK, VT_MODE_HARDTUNE, VT_MODE_HARMONY, VT_MODE_WALKIE,
    VT_MODE_MORPH, VT_MODE_DOUBLE, VT_MODE_COUNT   /* Talkbox removed 2026-10-09 */
} vt_mode;
#define VT_MACROS 5       /* char1, char2, mod, char4, char5 */
/* The engine the Voice FX personality runs as: an internal id one past the
 * Mode knob's 13 (the Mode knob is the Vocoder personality's; VT_MODE_COUNT
 * stays 13 for every table indexed by it). */
#define VT_MODE_VOICEFX VT_MODE_COUNT
#define VT_MODE_RESYNTH (VT_MODE_COUNT + 1)    /* the third personality's engine (hm.c) */
#define VT_MODE_MANGLER (VT_MODE_COUNT + 2)    /* the fourth (mangle.c) */
#define VT_MODE_SPECTRAL (VT_MODE_COUNT + 3)   /* the fifth (spectral.c) */
typedef enum { VT_ENGINE_VOCODER = 0, VT_ENGINE_VOICEFX, VT_ENGINE_RESYNTH, VT_ENGINE_MANGLER, VT_ENGINE_SPECTRAL } vt_engine;
/* The engines with preset banks, in the order of dsp_bank_renamed's `bank` argument. */
enum { VT_BANK_RESYNTH = 0, VT_BANK_MANGLER, VT_BANK_SPECTRAL };

/* Modes whose output stage keeps its peaks under TINYVOICE_OUTPUT_HEADROOM. */
static inline int vt_mode_headroom(int mode)
{
    return mode == VT_MODE_NIGHTCALL || (mode >= VT_MODE_SCREAM && mode <= VT_MODE_WALKIE) || mode == VT_MODE_VOICEFX ||
           mode == VT_MODE_RESYNTH || mode == VT_MODE_MANGLER || mode == VT_MODE_SPECTRAL;
}
/* The ceiling those modes keep into the master buffer: -6.1 dBFS (10^(-6.1/20)).
 * Applied after Spread and before Level, so at Level 0 dB no
 * peak passes it. */
#define TINYVOICE_OUTPUT_HEADROOM 0.4955f
/* After everything (Level included): +6 dB, so the module sits with the synths beside it (2026-12-06: the engines had
 * landed ~-17 dBFS RMS, a synth slot drowned them), into a linked look-ahead peak limiter at -1 dBFS (the soft limit
 * after it stays transparent). It sees a peak VT_OUTPUT_LOOKAHEAD samples early and eases the gain down to it, so
 * peaks are turned down rather than clipped off (2026-12-07: instant limiters distorted Spectral's peaky presets). */
#ifndef VT_OUTPUT_BOOST
#define VT_OUTPUT_BOOST 1.9953f          /* (the native tests build it at 1: they measure the engines against their ceiling) */
#endif
#define VT_OUTPUT_CEIL 0.8913f
#define VT_LIM_MAX 128
#ifndef VT_OUTPUT_LOOKAHEAD
#define VT_OUTPUT_LOOKAHEAD 88           /* 2 ms. 1 = none: instant, no delay (the native tests: sample-exact paths) */
#endif

typedef struct {
    float l[VT_LIM_MAX], r[VT_LIM_MAX];  /* the delayed signal */
    float need[VT_LIM_MAX];              /* the gain each of the last n samples asks for */
    float g[VT_LIM_MAX];                 /* the released gain's last n values: their mean is applied */
    float held, k_rel;
    int   n, w;
} vt_lim_t;

static inline void vt_lim_init(vt_lim_t *m, int n, float k_rel)
{
    m->n = n < 1 ? 1 : n > VT_LIM_MAX ? VT_LIM_MAX : n;
    m->w = 0; m->held = 1.0f; m->k_rel = k_rel;
    for (int i = 0; i < VT_LIM_MAX; i++) { m->l[i] = m->r[i] = 0.0f; m->need[i] = m->g[i] = 1.0f; }
}

/* One stereo sample: the boost, then the limiter; the output lags by n - 1 samples. The applied gain is the mean of n
 * values none of which exceeds what the outgoing sample asks for, so it never passes the ceiling. */
static inline void vt_output_stage(vt_lim_t *m, float boost, float *l, float *r)
{
    const float bl = *l * boost, br = *r * boost;
    const float al = bl < 0.0f ? -bl : bl, ar = br < 0.0f ? -br : br;
    const float pk = al > ar ? al : ar;
    const int n = m->n, w = m->w, old = w + 1 >= n ? 0 : w + 1;
    m->l[w] = bl; m->r[w] = br;
    m->need[w] = pk > VT_OUTPUT_CEIL ? VT_OUTPUT_CEIL / pk : 1.0f;
    float low = 1.0f;
    for (int i = 0; i < n; i++) if (m->need[i] < low) low = m->need[i];
    m->held += (low - m->held) * m->k_rel;
    if (low < m->held) m->held = low;
    m->g[w] = m->held;
    float sum = 0.0f;
    for (int i = 0; i < n; i++) sum += m->g[i];
    const float g = sum / (float)n;
    *l = m->l[old] * g;
    *r = m->r[old] * g;
    m->w = old;
}

/* Does this knob do anything in this mode? Where not, the screen shows "N/A"
 * (canvas.js carries the same table) and the DSP ignores turns of it.
 *   Key     Robot (the drone), Snap, Chords, Prism, Nightcall (the drone), HardTune, Morph, Double
 *   Scale   the pitch-snapping modes: Snap, Chords, Prism, HardTune, Morph, Double
 *   Retune  Snap, Chords, Morph, Double (Prism is a fixed 0 ms snap, HardTune is instant)
 *   Glide   Robot, Snap, Chords, Prism, Nightcall (carrier), HardTune, Morph, Double
 *   Beauty  Snap, Robot, Chords, Prism (the other engines never read it) */
static inline int vt_param_acts(int id, int mode)
{
    const int pad_lead = mode == VT_MODE_SNAP || mode == VT_MODE_CHORDS || mode == VT_MODE_PRISM ||
                         mode == VT_MODE_MORPH || mode == VT_MODE_DOUBLE || mode == VT_MODE_HARDTUNE;
    switch (id) {
    case VT_P_KEY:    return pad_lead || mode == VT_MODE_ROBOT || mode == VT_MODE_NIGHTCALL;
    case VT_P_SCALE:  return pad_lead;
    case VT_P_RETUNE: return mode == VT_MODE_SNAP || mode == VT_MODE_CHORDS || mode == VT_MODE_MORPH || mode == VT_MODE_DOUBLE;
    case VT_P_GLIDE:  return pad_lead || mode == VT_MODE_ROBOT || mode == VT_MODE_NIGHTCALL;
    case VT_P_BEAUTY: return mode == VT_MODE_SNAP || mode == VT_MODE_ROBOT || mode == VT_MODE_CHORDS || mode == VT_MODE_PRISM;
    default:          return 1;
    }
}
typedef enum { VT_SCALE_CHROMATIC = 0, VT_SCALE_MAJOR, VT_SCALE_MINOR, VT_SCALE_PENTATONIC, VT_SCALE_DORIAN } vt_scale;
typedef enum { VT_PTYPE_FLOAT = 0, VT_PTYPE_ENUM } vt_ptype;

typedef struct {
    const char *key;
    vt_ptype type;
    float min, max, def;
    const char *const *options;   /* enum only */
    int num_options;
    int transient;                /* performance toggle: left out of "state" */
} vt_param_def;

/* Opaque engine instance. One per FX slot; Schwung may create several. */
typedef struct vt vt_t;

/* Lifecycle. dsp_init returns NULL on failure. */
vt_t *dsp_init(int sample_rate);
void  dsp_cleanup(vt_t *vt);

/*
 * Audio. dsp_process_block is the Schwung format: stereo interleaved int16,
 * processed in place. dsp_process_block_f is the float core (same layout,
 * +-1.0 nominal) used by tests. The vocal is read as (L+R)/2.
 */
void dsp_process_block(vt_t *vt, int16_t *audio_inout, int frames);
void dsp_process_block_f(vt_t *vt, float *lr_inout, int frames);

/* Params by string key/value, as the host delivers them. Enums accept an
 * option name or an index. Out-of-range floats are clamped.
 * set returns 0 on success, -1 on unknown key/value.
 * get returns bytes written (excluding NUL) or -1 on unknown key / short buffer.
 * Besides the params, get accepts "viz" (see below), "voices", "scope",
 * "chain_params", "ui_hierarchy", "is_loading" and the readouts "pitch",
 * "target", "cents".
 * "state" (get and set) is a flat JSON object holding every saved param, e.g.
 *   {"mode":"Snap","auto":"On","key":"C",...,"retune":0,"mix":1}
 * set applies every recognised member and ignores the rest (unknown keys,
 * nested values), so older/newer snapshots load cleanly. */
int dsp_set_param(vt_t *vt, const char *key, const char *val);
int dsp_get_param(vt_t *vt, const char *key, char *buf, int buf_len);

/*
 * Params and presets without text, for a host whose controls live on another thread: it resolves names and parses
 * numbers there and hands the audio thread plain values. Nothing here reads or formats a string.
 *
 * dsp_set_value writes param `id` (vt_param_id) as dsp_set_param does: an enum takes the option index (rounded and
 * clamped), a float is clamped, and a knob the current mode does not use is ignored the same way. Returns 0, or -1 for an
 * unknown id, a value that is not finite, and Engine, Bank and Preset (engine, rs_bank, rs_preset), which look presets up
 * by name: change those with a patch.
 *
 * A patch is a whole sound captured as numbers: every saved param, each mode's knobs, the Resynth wavetable and the
 * Mangler's chord slots. Make one off the audio thread (set an instance up by text, or load a preset into it, then
 * capture it into dsp_patch_size() bytes of your own) and apply it on the audio thread to any instance. Performance
 * toggles (the looper, Demo) are left as they are.
 */
typedef struct vt_patch vt_patch_t;
int    dsp_set_value(vt_t *vt, int id, float value);
size_t dsp_patch_size(void);
void   dsp_patch_capture(const vt_t *vt, vt_patch_t *out);
void   dsp_patch_apply(vt_t *vt, const vt_patch_t *patch);
float  dsp_patch_value(const vt_patch_t *patch, int id);      /* 0 for an unknown id */

/* The pitch readout after the last block, as plain numbers (the "pitch", "target" and "cents" params as floats):
 * the tracked input pitch in Hz (0 = unvoiced or nothing tracked), the note it is being tuned or shifted to in Hz
 * (0 = none) and the input's error from it in cents. Any pointer may be NULL. Call it on the thread that processes
 * audio. */
void dsp_get_pitch_status(const vt_t *vt, float *detected_hz, float *target_hz, float *cents_error);

/* Raw 3-byte-or-less MIDI (status, d1, d2). Drives the carrier synth.
 * Channel messages on any channel but the one set by dsp_set_midi_channel
 * are ignored (counted for "diag"). */
void dsp_handle_midi(vt_t *vt, const uint8_t *msg, int len);
/* The slot's receive channel, 0-15 (host->slot_recv_channel); -1 = omni (the
 * slot receives All, or there is no slot context). Omni until set. */
void dsp_set_midi_channel(vt_t *vt, int channel);
/* The host's MIDI source for the next dsp_handle_midi call only (kept with
 * the last note-ons for "diag"). VT_MIDI_SOURCE_BROADCAST (the host's
 * MOVE_MIDI_SOURCE_FX_BROADCAST) is every track's MIDI sent to every audio
 * FX: its channel messages are ignored. The slot's own MIDI comes on its own
 * path (seen on the device: every own-channel note arrives as source 2 and
 * again as a broadcast; other tracks' notes only as broadcasts). */
#define VT_MIDI_SOURCE_BROADCAST 4
void dsp_set_midi_source(vt_t *vt, int source);

/* Host tempo (BPM) for Demo's 4-bar mode changes; 120 until set. */
void dsp_set_bpm(vt_t *vt, float bpm);
/* Host transport: beats since transport start at the start of the next block
 * (host->get_beat_position), < 0 when stopped. Bars are 4 beats. Freeze uses
 * it to start a bar take on the next downbeat. */
void dsp_set_transport(vt_t *vt, double beat);

/* Resynth's preset bank (rsbank.h), handed over once it is loaded. Built off the audio thread (rsbank_load) and
 * published here with a release store; the audio thread's rs_preset / rs_preset_count / rs_preset_name read it
 * with an acquire load. The instance owns it from then on (dsp_cleanup frees it). One handover per instance: a
 * second is refused (returns -1) and the caller keeps and frees its bank. NULL = none (0 presets). */
struct rsbank;
int dsp_set_rs_bank(vt_t *vt, struct rsbank *bank);
/* The same for Mangler's presets (the states that run Mangler): the Presets page lists this bank while the engine is Mangler. */
int dsp_set_mg_bank(vt_t *vt, struct rsbank *bank);
/* Replace a bank while the module runs (bankmgr.c: a bank was made, renamed, filled or removed). Returns the bank it
 * replaces (NULL if none), which the caller must NOT free at once: the audio thread may be reading it. Keep it a few
 * seconds, then free it. The Presets page keeps its place by the bank's and the preset's names. */
struct rsbank *dsp_swap_rs_bank(vt_t *vt, struct rsbank *bank);

/* Looper Save (loopsave.h): the capture the worker thread writes out, and where it goes. */
struct loopsave *dsp_loopsave(vt_t *vt);
/* A bank was renamed (call it BEFORE the swap of the lists): if the Presets page is on `old_name` of that engine's list, it
 * follows to `new_name` instead of falling back to Default. `bank` is VT_BANK_* (0 Resynth, 1 Mangler, 2 Spectral). */
void dsp_bank_renamed(vt_t *vt, int bank, const char *old_name, const char *new_name);
struct rsbank *dsp_swap_mg_bank(vt_t *vt, struct rsbank *bank);
/* The same for Spectral's presets (the states that run Spectral). */
int dsp_set_sp_bank(vt_t *vt, struct rsbank *bank);
struct rsbank *dsp_swap_sp_bank(vt_t *vt, struct rsbank *bank);

/* The Demo's recorded phrase (demo.h, demo_pcm_load), handed over once like the preset bank: the instance owns it from
 * then on and frees it. A second handover is refused (-1). Until it arrives, and when the module has none, the Demo
 * plays its synthetic phrase. */
struct demo_pcm;
int dsp_set_demo_pcm(vt_t *vt, struct demo_pcm *pcm);

/* Introspection (tests, UI plumbing). */
const vt_param_def *dsp_param_def(int id);          /* NULL if out of range */
int   dsp_param_index(const char *key);             /* -1 if unknown */
/* Knob name of macro `which` (0 char1, 1 char2, 2 mod, 3 char4, 4 char5) in `mode`; NULL if out of range. */
const char *dsp_macro_name(int mode, int which);
int   dsp_active_voices(const vt_t *vt);

/*
 * Visualizer feed, via get_param("viz"). Text, comma separated, mode dependent:
 *   Cher: "c,<f0_hz>,<target_hz>,<cents_error>"    (f0 = 0 when unvoiced)
 *   Daft: "d,<b0>,<b1>,...,<b15>"                   (envelope 0..255 per band)
 * Text keeps the host/JS boundary trivial; at 60 fps the cost is negligible.
 */

#ifdef __cplusplus
}
#endif
#endif /* TINYVOICE_DSP_H */
