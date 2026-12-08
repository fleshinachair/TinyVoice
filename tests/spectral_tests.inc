/* Copyright (c) 2026 Mathew Taylor — Licensed under GPL-3.0-only */
/* Spectral (src/dsp/spectral.c, sp_osc.c), the fifth personality. Included by test_main.c after mangler_tests.inc.
 * The sound is calibrated against the reference offline (in TinyVoice-lab, outside this repo): these check the engine and
 * the module. */

#include "spectral.h"

/* ASan / UBSan (SANITIZE=1) slow everything several fold: the CPU bound holds for the plain build only */
#if defined(__SANITIZE_ADDRESS__)
#define SP_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
#define SP_SANITIZED 1
#endif
#endif
#ifndef SP_SANITIZED
#define SP_SANITIZED 0
#endif

/* the bare engine: a harmonic tone at f Hz in (40 harmonics: a voice's spectrum reaches past 5 kHz, and so does some
 * carriers' energy), n samples out (left, right) */
static void sp_run(sp_t *s, double f, float a, int n, float *l, float *r)
{
    static long ph = 0;
    for (int i = 0; i < n; i++) {
        const float x = f > 0.0 ? a * tone(f, (int)(ph + i), 40, VT_SAMPLE_RATE) : 0.0f;
        float yl, yr;
        sp_tick(s, x, f > 0.0 ? (float)(VT_SAMPLE_RATE / f) : 0.0f, &yl, &yr);
        if (l) l[i] = yl;
        if (r) r[i] = yr;
    }
    ph += n;
}

static void test_spectral_characters(void)
{
    /* every Character at the corners and middle of Shape x Color: finite, sounding, bounded; the tonal ones at the sung
     * pitch (a 220 Hz voice, A3: Retune leaves it where it is) */
    static sp_t s;
    static float l[VT_SAMPLE_RATE], r[VT_SAMPLE_RATE];
    static const float v[3] = { 0.0f, 0.5f, 1.0f };
    for (int c = 0; c < SP_NCHAR; c++) {
        for (int a = 0; a < 3; a++) {
            for (int b = 0; b < 3; b++) {
                sp_init(&s, VT_SAMPLE_RATE);
                sp_params p = s.p;
                p.character = c; p.shape = v[a]; p.color = v[b];
                sp_set(&s, &p);
                sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, l, r);
                double peak = 0.0;
                int finite = 1;
                for (int i = 0; i < VT_SAMPLE_RATE; i++) {
                    finite &= isfinite(l[i]) && isfinite(r[i]);
                    if (fabs(l[i]) > peak) peak = fabs(l[i]);
                    if (fabs(r[i]) > peak) peak = fabs(r[i]);
                }
                CHECK(finite);
                const double lv = rms_of(l + VT_SAMPLE_RATE / 2, VT_SAMPLE_RATE / 2);
                if (!(lv > 3e-4 && peak < 4.0)) printf("  character %d shape %.1f color %.1f: rms %.4f peak %.2f\n", c, v[a], v[b], lv, peak);
                CHECK(lv > 3e-4 && peak < 4.0);                     /* sounding (-70 dBFS: Static's gated, high-passed hiss through the
                                                                     * envelope of a voice is quiet), bounded */
                if (!spo_is_texture(c) && c != SP_ORACLE && c != SP_CORRUPT && a == 0 && b == 0) {
                    const double f = rs_pitch(l + VT_SAMPLE_RATE / 2, 8192);
                    const double ct = f > 0.0 ? 1200.0 * log2(f / 220.0) : 9999.0;
                    if (fabs(ct) > 30.0) printf("  character %d: %.2f Hz\n", c, f);
                    CHECK(fabs(ct) < 30.0);
                }
            }
        }
    }
    CHECK(sp_family(SP_UNISON) == SP_FAM_NATURAL && sp_family(SP_ORACLE) == SP_FAM_NATURAL);
    CHECK(sp_family(SP_POLYSYNC) == SP_FAM_SYNTHETIC && sp_family(SP_MECHA) == SP_FAM_SYNTHETIC);
    CHECK(sp_family(SP_CORRUPT) == SP_FAM_TEXTURE && sp_family(SP_DATA) == SP_FAM_TEXTURE);
}

static void test_spectral_retune(void)
{
    /* a 230 Hz voice (between A3 and A#3): Retune 100 % at Speed 0 sings A#3 (233.08), Retune 0 leaves 230; Pitch +12 an
     * octave up; in C major the nearest scale note is A3 (220) */
    static sp_t s;
    static float l[VT_SAMPLE_RATE];
    static const struct { float retune; int scale; float pitch; double want; } c[] = {
        { 1.0f, SP_SCALE_CHROMATIC, 0.0f, 233.08 }, { 0.0f, SP_SCALE_CHROMATIC, 0.0f, 230.0 },
        { 1.0f, SP_SCALE_CHROMATIC, 12.0f, 466.16 }, { 1.0f, SP_SCALE_MAJOR, 0.0f, 220.0 },
    };
    for (size_t k = 0; k < sizeof c / sizeof c[0]; k++) {
        sp_init(&s, VT_SAMPLE_RATE);
        sp_params p = s.p;
        p.character = SP_POLYSYNC; p.color = 0.0f; p.retune = c[k].retune; p.speed_ms = 0.0f; p.scale = c[k].scale; p.pitch = c[k].pitch;
        sp_set(&s, &p);
        sp_run(&s, 230.0, 0.2f, VT_SAMPLE_RATE, l, NULL);
        const double f = rs_pitch(l + VT_SAMPLE_RATE / 2, 8192);
        const double ct = f > 0.0 ? 1200.0 * log2(f / c[k].want) : 9999.0;
        if (fabs(ct) > 15.0) printf("  retune %.0f scale %d pitch %.0f: %.2f Hz (want %.2f)\n", (double)c[k].retune, c[k].scale, (double)c[k].pitch, f, c[k].want);
        CHECK(fabs(ct) < 15.0);
    }
}

static void test_spectral_harmony(void)
{
    /* the voice tables: offsets in semitones, the ratios they make */
    float st[SP_VOICES];
    static const struct { int h; int n; float st[4]; } t[] = {
        { SP_HARM_OFF, 1, { 0 } }, { SP_HARM_OCTAVE, 2, { 0, 12 } }, { SP_HARM_FIFTH, 2, { 0, 7 } }, { SP_HARM_OCT5, 3, { 0, 7, 12 } },
        { SP_HARM_MAJ, 3, { 0, 4, 7 } }, { SP_HARM_MIN, 3, { 0, 3, 7 } }, { SP_HARM_SEVENTH, 4, { 0, 4, 7, 10 } },
    };
    for (size_t k = 0; k < sizeof t / sizeof t[0]; k++) {
        CHECK(sp_harmony_offsets(t[k].h, st) == t[k].n);
        for (int i = 0; i < t[k].n; i++) CHECK(st[i] == t[k].st[i]);
    }
    CHECK(sp_harmony_offsets(SP_HARM_PADS, st) == 0);                                    /* the pads' own notes */
    CHECK(fabs(pow(2.0, 7.0 / 12.0) - 1.4983) < 1e-4 && fabs(pow(2.0, 4.0 / 12.0) - 1.2599) < 1e-4);

    /* in the engine: a 220 Hz voice in Octave sounds 220 and 440; Maj Triad 220, 277.2, 329.6; MIDI Pads (C4, E4) sounds
     * the pads and not the voice */
    static sp_t s;
    static float l[VT_SAMPLE_RATE * 2];
    sp_init(&s, VT_SAMPLE_RATE);
    sp_params p = s.p;
    p.character = SP_POLYSYNC; p.color = 1.0f; p.resolution = 0.0f; p.harmony = SP_HARM_MAJ;
    sp_set(&s, &p);
    CHECK(sp_voices(&s) == 3);
    sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE * 2, l, NULL);
    const double base = band_at(l + VT_SAMPLE_RATE, 16384, 250.0);
    CHECK(band_at(l + VT_SAMPLE_RATE, 16384, 220.0) > 5.0 * base);
    CHECK(band_at(l + VT_SAMPLE_RATE, 16384, 277.18) > 5.0 * base);
    CHECK(band_at(l + VT_SAMPLE_RATE, 16384, 329.63) > 5.0 * base);

    sp_init(&s, VT_SAMPLE_RATE);
    p = s.p;
    p.character = SP_POLYSYNC; p.color = 1.0f; p.resolution = 0.0f; p.harmony = SP_HARM_PADS;
    sp_set(&s, &p);
    CHECK(sp_voices(&s) == 0);                                                           /* no pad: silent */
    const int pads[2] = { 60, 64 };
    sp_set_pads(&s, pads, 2);
    CHECK(sp_voices(&s) == 2);
    sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE * 2, l, NULL);
    const double b2 = band_at(l + VT_SAMPLE_RATE, 16384, 290.0);
    CHECK(band_at(l + VT_SAMPLE_RATE, 16384, 261.63) > 5.0 * b2 && band_at(l + VT_SAMPLE_RATE, 16384, 329.63) > 5.0 * b2);
    CHECK(band_at(l + VT_SAMPLE_RATE, 16384, 220.0) < 0.2 * band_at(l + VT_SAMPLE_RATE, 16384, 261.63));
}

static void test_spectral_freeze(void)
{
    /* Hold: the envelope and the pitch stay after the voice stops (the reference drones on); Off: it goes quiet */
    static sp_t s;
    static float l[VT_SAMPLE_RATE];
    for (int hold = 0; hold < 2; hold++) {
        sp_init(&s, VT_SAMPLE_RATE);
        sp_params p = s.p;
        p.character = SP_POLYSYNC; p.freeze = hold ? SP_FREEZE_HOLD : SP_FREEZE_OFF; p.breath = 0.0f;
        sp_set(&s, &p);
        sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE / 2, l, NULL);
        const double on = rms_of(l + VT_SAMPLE_RATE / 4, VT_SAMPLE_RATE / 4);
        sp_run(&s, 0.0, 0.0f, VT_SAMPLE_RATE, l, NULL);
        const double after = rms_of(l + VT_SAMPLE_RATE / 2, VT_SAMPLE_RATE / 2);
        if (hold) {
            CHECK(after > 0.3 * on);
            const double f = rs_pitch(l + VT_SAMPLE_RATE / 2, 8192);
            CHECK(f > 0.0 && fabs(1200.0 * log2(f / 220.0)) < 30.0);
        } else {
            CHECK(after < 0.01 * on);
        }
    }
    /* 1/8 at 120 bpm: a new snapshot every 250 ms on the beat grid, and none between */
    sp_init(&s, VT_SAMPLE_RATE);
    sp_params p = s.p;
    p.character = SP_POLYSYNC; p.freeze = SP_FREEZE_8;
    sp_set(&s, &p);
    sp_set_bpm(&s, 120.0f);
    sp_set_beat(&s, 0.0);
    int takes = 0, between = 0;
    float last = -1.0f;
    for (int hop = 0; hop < (2 * VT_SAMPLE_RATE) / SP_HOP; hop++) {
        const double f = 150.0 + 100.0 * (double)hop / 600.0;                           /* a voice that keeps moving */
        sp_run(&s, f, 0.2f, SP_HOP, NULL, NULL);
        float sum = 0.0f;
        for (int b = 0; b < SP_N / 2 + 1; b++) sum += s.pow_env[b];
        if (sum != last) {
            takes++;
            const double at = s.clock / (0.25 * VT_SAMPLE_RATE);
            if (at - floor(at) > (double)SP_HOP / (0.25 * VT_SAMPLE_RATE) + 1e-9) between++;
        }
        last = sum;
    }
    CHECK(takes >= 7 && takes <= 9);                                                     /* 2 s / 250 ms */
    CHECK(between == 0);
}

static void test_spectral_preset_voices_eq(void)
{
    /* "sp_voices" and "sp_eq" (what a converted preset carries): text and back, bad text refused and changing nothing */
    sp_pv pv[SP_VOICES];
    int n = 0;
    float eq[SP_EQ_BANDS] = { 0 };
    char t[SP_EQ_STR];
    CHECK(sp_voices_parse("0,-1,1,0,0;7,0,0.5,-0.75,1", pv, &n) == 0 && n == 2 && pv[1].fixed == 1 && pv[1].interval == 7.0f);
    CHECK(sp_voices_format(pv, n, t, sizeof t) > 0 && strcmp(t, "0,-1,1,0,0;7,0,0.5,-0.75,1") == 0);
    CHECK(sp_voices_parse("1,2,3", pv, &n) == -1 && n == 2);
    CHECK(sp_eq_parse("0,0,-24,12.5,99", eq) == 0 && eq[2] == -24.0f && eq[3] == 12.5f && eq[4] == 24.0f && eq[5] == 0.0f);
    CHECK(sp_eq_format(eq, t, sizeof t) > 0 && strcmp(t, "0,0,-24,12.5,24") == 0);
    CHECK(sp_eq_parse("1,x", eq) == -1 && eq[3] == 12.5f);
    CHECK(sp_eq_parse("", eq) == 0 && eq[3] == 0.0f && sp_eq_format(eq, t, sizeof t) == 0);

    static sp_t s;
    static float l[VT_SAMPLE_RATE], r[VT_SAMPLE_RATE];
    /* a preset's own voices: each at its interval and place; a fixed one ignores the voice's pitch (C4 + interval) */
    sp_init(&s, VT_SAMPLE_RATE);
    sp_params p = s.p;
    p.character = SP_POLYSYNC; p.breath = 0.0f; p.harmony = SP_HARM_PRESET;
    CHECK(sp_voices_parse("7,0,1,-1,0;0,0,1,1,1", p.pv, &p.n_pv) == 0);
    sp_set(&s, &p);
    CHECK(sp_voices(&s) == 2);
    sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, l, r);
    const float *lt = l + VT_SAMPLE_RATE / 2, *rt = r + VT_SAMPLE_RATE / 2;
    CHECK(band_at(lt, 16384, 329.63) > 10.0 * band_at(rt, 16384, 329.63));
    CHECK(band_at(rt, 16384, 261.63) > 10.0 * band_at(lt, 16384, 261.63));

    /* the EQ on the envelope: a boost at 2.2 kHz raises that region against 440 Hz, a cut lowers it */
    double at[3];
    for (int k = 0; k < 3; k++) {
        sp_init(&s, VT_SAMPLE_RATE);
        p = s.p;
        p.character = SP_POLYSYNC; p.breath = 0.0f;
        p.eq_db[15] = k == 1 ? 18.0f : k == 2 ? -24.0f : 0.0f;
        sp_set(&s, &p);
        sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, l, NULL);
        at[k] = band_at(l + VT_SAMPLE_RATE / 2, 16384, 2200.0) / band_at(l + VT_SAMPLE_RATE / 2, 16384, 440.0);
    }
    CHECK(at[1] > 4.0 * at[0] && at[2] < 0.5 * at[0]);

    /* the EQ on a tonal carrier comes after the fit, so it is as deep as set (the reference: a run of bands at -12 reads
     * -12, at -24 nearly a kill) however little of it the all-pole fit could hold; at Resolution 0 it is smeared over ~2 kHz */
    double run[5];
    for (int k = 0; k < 5; k++) {
        sp_init(&s, VT_SAMPLE_RATE);
        p = s.p;
        p.character = SP_POLYSYNC; p.breath = 0.0f;
        p.resolution = k >= 3 ? 0.0f : 1.0f;
        for (int i = 12; i < 17; i++) p.eq_db[i] = k == 1 || k == 4 ? -12.0f : k == 2 ? -24.0f : 0.0f;
        sp_set(&s, &p);
        sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, l, NULL);
        run[k] = band_at(l + VT_SAMPLE_RATE / 2, 16384, 1760.0) / band_at(l + VT_SAMPLE_RATE / 2, 16384, 440.0);
    }
    printf("  EQ run 1.3-2.2 kHz at 1.76 kHz: -12 %.1f dB, -24 %.1f dB, -12 at Resolution 0 %.1f dB\n",
           10.0 * log10(run[1] / run[0]), 10.0 * log10(run[2] / run[0]), 10.0 * log10(run[4] / run[3]));
    CHECK(run[1] < 0.13 * run[0] && run[1] > 0.03 * run[0]);
    CHECK(run[2] < 0.01 * run[0]);                      /* (the tables' read images floor it near -30 dB) */
    CHECK(run[4] > 0.5 * run[3] && run[4] < 2.0 * run[3]);       /* (the reference: a run this narrow is all but gone) */
    /* extreme EQs (kills beside full boosts) stay finite at every Resolution, moving or not: a NaN in the lattice never
     * clears */
    for (int k = 0; k < 6; k++) {
        sp_init(&s, VT_SAMPLE_RATE);
        p = s.p;
        p.character = k < 3 ? SP_MECHA : SP_CHORAL; p.breath = k & 1 ? 1.0f : 0.0f;
        p.resolution = (float)(k % 3) * 0.37f;
        for (int i = 0; i < SP_EQ_BANDS; i++) p.eq_db[i] = (i / 3) & 1 ? 24.0f : -24.0f;
        sp_set(&s, &p);
        int finite = 1;
        for (int blk = 0; blk < 8; blk++) {
            p.resolution = fminf(p.resolution + 0.13f, 1.0f);
            p.eq_db[blk] = -p.eq_db[blk];
            sp_set(&s, &p);
            sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE / 8, l, r);
            for (int i = 0; i < VT_SAMPLE_RATE / 8; i++) if (!isfinite(l[i]) || !isfinite(r[i])) finite = 0;
        }
        CHECK(finite);
    }

    /* the output is held near the input's level, whatever the Character */
    for (int c = 0; c < SP_NCHAR; c++) {
        if (spo_is_texture(c)) continue;
        sp_init(&s, VT_SAMPLE_RATE);
        p = s.p;
        p.character = c;
        sp_set(&s, &p);
        sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, NULL, NULL);
        sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, l, NULL);
        static float in[VT_SAMPLE_RATE];
        for (int i = 0; i < VT_SAMPLE_RATE; i++) in[i] = 0.2f * tone(220.0, i, 40, VT_SAMPLE_RATE);
        const double db = 20.0 * log10(rms_of(l, VT_SAMPLE_RATE) / rms_of(in, VT_SAMPLE_RATE));
        if (fabs(db) > 6.0) printf("  character %d: %+.1f dB against the input\n", c, db);
        CHECK(fabs(db) <= 6.0);
    }

    /* Hold picked in silence holds the voice that comes, not the silence */
    sp_init(&s, VT_SAMPLE_RATE);
    p = s.p;
    p.character = SP_POLYSYNC; p.freeze = SP_FREEZE_HOLD; p.breath = 0.0f;
    sp_set(&s, &p);
    sp_run(&s, 0.0, 0.0f, VT_SAMPLE_RATE / 2, NULL, NULL);
    sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE / 2, l, NULL);
    const double on = rms_of(l + VT_SAMPLE_RATE / 4, VT_SAMPLE_RATE / 4);
    sp_run(&s, 0.0, 0.0f, VT_SAMPLE_RATE, l, NULL);
    CHECK(on > 0.01 && rms_of(l + VT_SAMPLE_RATE / 2, VT_SAMPLE_RATE / 2) > 0.3 * on);

    /* through the module: both travel in "state", and the long Freeze rates are options */
    static char st[16384];
    vt_t *a = dsp_init(VT_SAMPLE_RATE), *b = dsp_init(VT_SAMPLE_RATE);
    dsp_set_param(a, "engine", "Spectral");
    dsp_set_param(a, "sp_harmony", "Preset");
    CHECK(dsp_set_param(a, "sp_voices", "0,-1,1,0,0;7,0,0.5,-0.75,1") == 0);
    CHECK(dsp_set_param(a, "sp_eq", "0,0,-24,12.5") == 0);
    CHECK(dsp_set_param(a, "sp_freeze", "1/2") == 0 && dsp_set_param(a, "sp_freeze", "1/1") == 0);
    CHECK(dsp_get_param(a, "state", st, sizeof st) > 0);
    CHECK(dsp_set_param(b, "state", st) == 0);
    char v[SP_EQ_STR];
    CHECK(dsp_get_param(b, "sp_voices", v, sizeof v) > 0 && strcmp(v, "0,-1,1,0,0;7,0,0.5,-0.75,1") == 0);
    CHECK(dsp_get_param(b, "sp_eq", v, sizeof v) > 0 && strcmp(v, "0,0,-24,12.5") == 0);
    CHECK(dsp_get_param(b, "sp_freeze", v, sizeof v) > 0 && strcmp(v, "1/1") == 0);
    dsp_cleanup(a); dsp_cleanup(b);
}

static void test_spectral_movement(void)
{
    /* sp_mod: text and back; bad text refused and changing nothing */
    static sp_mod m, m2;
    static char t[SP_MOD_STR];
    char hex[2 * SP_CURVE_N + 1];
    for (int i = 0; i < SP_CURVE_N; i++) snprintf(hex + 2 * i, 3, "%02x", i * 4);              /* a rising ramp */
    snprintf(t, sizeof t, "L,4,1,3,0;C,2,-0.5,%s;F,0.001,0.125,1,0;M,0.25;R,0,v1lvl,1,0;R,1,s3,0.5,1;R,3,shape,0.5,0;E,0.1,1,0,-24", hex);
    t[strlen(t) - 4] = '\0';                                                                    /* (an E with too few bands) */
    CHECK(sp_mod_parse(t, &m) == -1);
    strcat(t, ",0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0");
    CHECK(sp_mod_parse(t, &m) == 0 && m.n_src == 4 && m.n_route == 3 && m.eq_on && m.src[1].curve[10] == 40);
    CHECK(m.route[1].dst == SP_MD_SOURCE + 3 && m.route[1].bipolar == 1 && m.src[0].shape == 3);
    CHECK(sp_mod_format(&m, t, sizeof t) > 0 && sp_mod_parse(t, &m2) == 0 && memcmp(&m, &m2, sizeof m) == 0);
    CHECK(sp_mod_parse("R,2,shape,1,0;L,4,1,0,0", &m2) == -1 && m2.n_src == 4);                  /* a route from no source */
    CHECK(sp_mod_parse("L,4,1,0,0;R,0,nowhere,1,0", &m2) == -1);
    CHECK(sp_mod_parse("", &m2) == 0 && m2.n_src == 0 && m2.n_route == 0);

    /* the reference's intervals: steps of a major scale */
    CHECK(fabsf(sp_steps_to_st(1.0f) - 2.0f) < 1e-5f && fabsf(sp_steps_to_st(3.0f) - 5.0f) < 1e-5f);
    CHECK(fabsf(sp_steps_to_st(7.0f) - 12.0f) < 1e-5f && fabsf(sp_steps_to_st(14.0f) - 24.0f) < 1e-5f);
    CHECK(fabsf(sp_steps_to_st(-2.0f) + 3.0f) < 1e-5f && fabsf(sp_steps_to_st(3.5f) - 6.0f) < 1e-5f);
    for (float x = -14.0f; x <= 14.0f; x += 0.25f) CHECK(fabsf(sp_st_to_steps(sp_steps_to_st(x)) - x) < 1e-4f);
    CHECK(fabsf(sp_weight_gain(2.0f) - 1.585f) < 1e-4f && fabsf(sp_weight_gain(1.0f) - 1.0f) < 1e-6f && sp_weight_gain(0.0f) == 0.0f);

    static sp_t s;
    static float l[2 * VT_SAMPLE_RATE];
    sp_params p;
    /* a square LFO (a beat at 120 bpm: half a second) on voice 1's Weight: sound for the first half of each cycle only */
    sp_init(&s, VT_SAMPLE_RATE);
    sp_set_bpm(&s, 120.0f);
    p = s.p;
    p.character = SP_POLYSYNC; p.breath = 0.0f; p.harmony = SP_HARM_PRESET;
    CHECK(sp_voices_parse("0,0,0,0,0", p.pv, &p.n_pv) == 0);
    CHECK(sp_mod_parse("L,1,1,3,0;R,0,v1lvl,1,0", &m) == 0);
    sp_set_mod(&s, &m);
    sp_set(&s, &p);
    sp_run(&s, 220.0, 0.2f, 2 * VT_SAMPLE_RATE, l, NULL);                                    /* (cycles 1..3: 2 s) */
    double on = 0.0, off = 0.0;
    for (int c = 1; c < 4; c++) {                                                               /* cycles 1..3 */
        on += rms_of(l + (c * VT_SAMPLE_RATE) / 2 + 2000, VT_SAMPLE_RATE / 4 - 4000);
        off += rms_of(l + (c * VT_SAMPLE_RATE) / 2 + VT_SAMPLE_RATE / 4 + 2000, VT_SAMPLE_RATE / 4 - 4000);
    }
    if (!(on > 20.0 * off)) printf("  square on Weight: on %.4f off %.4f\n", on, off);
    CHECK(on > 20.0 * off);

    /* the same square on Pitch, 7 steps: an octave up for the first half, the sung pitch for the second */
    sp_init(&s, VT_SAMPLE_RATE);
    sp_set_bpm(&s, 120.0f);
    p = s.p;
    p.character = SP_POLYSYNC; p.breath = 0.0f;
    CHECK(sp_mod_parse("L,2,1,3,0;R,0,pitch,7,0", &m) == 0);                                     /* (a second per cycle) */
    sp_set_mod(&s, &m);
    sp_set(&s, &p);
    sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, NULL, NULL);
    sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, l, NULL);
    const double up = rs_pitch(l + 4000, 8192), down = rs_pitch(l + VT_SAMPLE_RATE / 2 + 4000, 8192);
    if (!(fabs(1200.0 * log2(up / 440.0)) < 30.0 && fabs(1200.0 * log2(down / 220.0)) < 30.0)) printf("  square on Pitch: %.1f Hz, %.1f Hz\n", up, down);
    CHECK(fabs(1200.0 * log2(up / 440.0)) < 30.0 && fabs(1200.0 * log2(down / 220.0)) < 30.0);

    /* moved Pitch and Octave land on whole steps and whole octaves (the reference rounds them: 0.4 of a step is no
     * move, a random LFO on a fraction of a step does not detune), and the shift is taken in the scale, fixed voices
     * too: G3 fixed in C minor, +1 step is Ab3. The square's first half moves, its second half does not. */
    static const struct { const char *route; double moved; } mv[] = {
        { "R,0,pitch,0.4,0", 196.00 }, { "R,0,pitch,1,0", 207.65 }, { "R,0,pitch,2,0", 233.08 },
        { "R,0,v1oct,0.4,0", 196.00 }, { "R,0,v1oct,0.6,0", 392.00 } };
    for (int k = 0; k < (int)(sizeof mv / sizeof mv[0]); k++) {
        sp_init(&s, VT_SAMPLE_RATE);
        sp_set_bpm(&s, 120.0f);
        p = s.p;
        p.character = SP_POLYSYNC; p.breath = 0.0f; p.harmony = SP_HARM_PRESET;
        p.root = 0; p.scale = SP_SCALE_MINOR;
        CHECK(sp_voices_parse("7,-1,1,0,1", p.pv, &p.n_pv) == 0);
        snprintf(t, sizeof t, "L,2,1,3,0;%s", mv[k].route);
        CHECK(sp_mod_parse(t, &m) == 0);
        sp_set_mod(&s, &m);
        sp_set(&s, &p);
        sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, NULL, NULL);
        sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE, l, NULL);
        const double a = rs_pitch(l + 4000, 8192), b = rs_pitch(l + VT_SAMPLE_RATE / 2 + 4000, 8192);
        const int ok = fabs(1200.0 * log2(a / mv[k].moved)) < 15.0 && fabs(1200.0 * log2(b / 196.0)) < 15.0;
        if (!ok) printf("  %s on fixed G3: %.1f Hz (want %.1f), %.1f Hz (want 196.0)\n", mv[k].route, a, mv[k].moved, b);
        CHECK(ok);
    }

    /* the sources' laws: a curve read on the beat grid (a ramp: its value is the phase), Level below 0 turns it over,
     * a follower of a steady tone, a macro driven past its top is held at 1 */
    sp_init(&s, VT_SAMPLE_RATE);
    sp_set_bpm(&s, 120.0f);
    for (int i = 0; i < SP_CURVE_N; i++) snprintf(hex + 2 * i, 3, "%02x", (unsigned)(255 * i / SP_CURVE_N));
    snprintf(t, sizeof t, "C,4,1,%s;C,4,-1,%s;F,0.001,0.125,1,0;M,0.9;R,0,s3,0.5,0;R,3,shape,0,0", hex, hex);
    CHECK(sp_mod_parse(t, &m) == 0);
    sp_set_mod(&s, &m);
    p = s.p;
    sp_set(&s, &p);
    sp_run(&s, 220.0, 0.2f, VT_SAMPLE_RATE / 2, NULL, NULL);                                    /* a quarter of the curve's 2 s */
    CHECK(fabsf(s.ms_val[0] - 0.25f) < 0.02f && fabsf(s.ms_val[1] - 0.75f) < 0.02f);
    float pk = 0.0f;
    for (int i = 0; i < 2000; i++) pk = fmaxf(pk, fabsf(0.2f * tone(220.0, i, 40, VT_SAMPLE_RATE)));
    const float want = 0.70f * powf(pk, 0.54f);
    if (!(fabsf(s.ms_val[2] - want) < 0.15f * want)) printf("  follower %.3f, want %.3f\n", s.ms_val[2], want);
    CHECK(fabsf(s.ms_val[2] - want) < 0.15f * want);                                            /* (a peak follower reads a
                                                                                                 * spiky tone a little low) */
    CHECK(s.ms_val[3] == 1.0f);                                                                 /* 0.9 + 0.5 x 0.25: held at 1 */

    /* through the module: "sp_mod" travels in "state" and is gone after a preset without it */
    static char st[16384];
    vt_t *a = dsp_init(VT_SAMPLE_RATE), *b = dsp_init(VT_SAMPLE_RATE);
    dsp_set_param(a, "engine", "Spectral");
    CHECK(dsp_set_param(a, "sp_mod", "L,4,0.5,0,0.25;R,0,formant,12,1") == 0);
    CHECK(dsp_set_param(a, "sp_mod", "L,4,0.5,0,0.25;R,1,formant,12,1") == -1);
    CHECK(dsp_get_param(a, "state", st, sizeof st) > 0 && strstr(st, "\"sp_mod\":\"L,4,0.5,0,0.25;R,0,formant,12,1\""));
    CHECK(dsp_set_param(b, "state", st) == 0);
    CHECK(dsp_get_param(b, "sp_mod", t, sizeof t) > 0 && strcmp(t, "L,4,0.5,0,0.25;R,0,formant,12,1") == 0);
    static float blk[2 * 128];
    for (int bn = 0; bn < 400; bn++) {
        for (int i = 0; i < 128; i++) blk[2 * i] = blk[2 * i + 1] = 0.3f * tone(150.0, bn * 128 + i, 20, VT_SAMPLE_RATE);
        dsp_process_block_f(b, blk, 128);
        for (int i = 0; i < 256; i++) CHECK(isfinite(blk[i]));
    }
    dsp_cleanup(a); dsp_cleanup(b);
}

static void test_spectral_state(void)
{
    /* Spectral's params round-trip through "state", clamp at their limits and take their options by name */
    static char st[16384];
    vt_t *a = dsp_init(VT_SAMPLE_RATE), *b = dsp_init(VT_SAMPLE_RATE);
    CHECK(dsp_set_param(a, "engine", "Spectral") == 0);
    CHECK(dsp_set_param(a, "sp_character", "Liquid") == 0 && dsp_set_param(a, "sp_harmony", "Min Triad") == 0);
    CHECK(dsp_set_param(a, "sp_freeze", "1/16") == 0 && dsp_set_param(a, "sp_scale", "Pentatonic") == 0);
    CHECK(dsp_set_param(a, "sp_formant", "99") == 0 && dsp_set_param(a, "sp_speed", "-5") == 0);
    CHECK(dsp_get_param(a, "state", st, sizeof st) > 0);
    CHECK(dsp_set_param(b, "state", st) == 0);
    char v[64];
    dsp_get_param(b, "engine", v, sizeof v);       CHECK(strcmp(v, "Spectral") == 0);
    dsp_get_param(b, "sp_character", v, sizeof v); CHECK(strcmp(v, "Liquid") == 0);
    dsp_get_param(b, "sp_harmony", v, sizeof v);   CHECK(strcmp(v, "Min Triad") == 0);
    dsp_get_param(b, "sp_freeze", v, sizeof v);    CHECK(strcmp(v, "1/16") == 0);
    dsp_get_param(b, "sp_formant", v, sizeof v);   CHECK(atof(v) == 24.0);
    dsp_get_param(b, "sp_speed", v, sizeof v);     CHECK(atof(v) == 0.0);
    CHECK(dsp_set_param(b, "sp_character", "Nope") != 0 || (dsp_get_param(b, "sp_character", v, sizeof v) > 0 && strcmp(v, "Liquid") == 0));
    dsp_cleanup(a); dsp_cleanup(b);
}

static void test_spectral_isolation(void)
{
    /* Spectral's controls do not move the other engines', and the other way round; the module runs it on its own */
    static char after[16384];
    static float out[8192];
    vt_t *vt = dsp_init(VT_SAMPLE_RATE);
    dsp_set_param(vt, "mode", "Robot");
    dsp_set_param(vt, "engine", "Mangler");
    dsp_set_param(vt, "mg_pitch", "5");
    dsp_set_param(vt, "engine", "Spectral");
    dsp_set_param(vt, "sp_character", "Mecha");
    dsp_set_param(vt, "sp_pitch", "-7");
    mg_run(vt, 220.0, 0.2f, 8192, out, NULL);
    for (int i = 0; i < 8192; i++) CHECK(isfinite(out[i]));
    CHECK(rms_of(out + 4096, 4096) > 0.001);
    dsp_set_param(vt, "engine", "Vocoder");
    dsp_get_param(vt, "state", after, sizeof after);
    CHECK(strstr(after, "\"mode\":\"Robot\"") != NULL && strstr(after, "\"mg_pitch\":5") != NULL);
    CHECK(strstr(after, "\"sp_character\":\"Mecha\"") != NULL && strstr(after, "\"sp_pitch\":-7") != NULL);
    mg_run(vt, 220.0, 0.2f, 8192, out, NULL);
    for (int i = 0; i < 8192; i++) CHECK(isfinite(out[i]));
    dsp_cleanup(vt);
}

static void test_spectral_numeric_safety(void)
{
    /* every Character at the extremes of every control, a hot input, then silence: finite, and under the output ceiling */
    static float out[4096], outr[4096];
    for (int c = 0; c < SP_NCHAR; c++) {
        for (int ext = 0; ext < 2; ext++) {
            vt_t *vt = dsp_init(VT_SAMPLE_RATE);
            dsp_set_param(vt, "engine", "Spectral");
            dsp_set_param(vt, "sp_character", dsp_param_def(VT_P_SP_CHAR)->options[c]);
            dsp_set_param(vt, "sp_shape", ext ? "1" : "0"); dsp_set_param(vt, "sp_color", ext ? "0" : "1");
            dsp_set_param(vt, "sp_formant", ext ? "24" : "-24"); dsp_set_param(vt, "sp_resolution", ext ? "1" : "0");
            dsp_set_param(vt, "sp_harmony", "7th"); dsp_set_param(vt, "sp_pitch", ext ? "24" : "-24");
            dsp_set_param(vt, "sp_tilt", ext ? "1" : "-1"); dsp_set_param(vt, "sp_detune", "1"); dsp_set_param(vt, "sp_width", "1");
            dsp_set_param(vt, "sp_blur", ext ? "0.95" : "0"); dsp_set_param(vt, "sp_volume", "12");
            dsp_set_param(vt, "sp_freeze", ext ? "1/16" : "Off");
            for (int rep = 0; rep < 3; rep++) {
                mg_run(vt, 90.0 + 300.0 * rep, 0.9f, 4096, out, outr);
                for (int i = 0; i < 4096; i++) {
                    CHECK(isfinite(out[i]) && isfinite(outr[i]));
                    CHECK(fabsf(out[i]) <= VT_OUTPUT_CEIL + 1e-4f && fabsf(outr[i]) <= VT_OUTPUT_CEIL + 1e-4f);
                }
            }
            float z[2 * 128] = {0};
            for (int n = 0; n < 40; n++) { dsp_process_block_f(vt, z, 128); for (int i = 0; i < 256; i++) CHECK(isfinite(z[i])); }
            dsp_cleanup(vt);
        }
    }
}

static void test_spectral_cpu(void)
{
    /* the heaviest settings: 4 voices (7th) at full Resolution, Unison (7 readers each) and Liquid (8 grains each), the
     * whole module */
    static const char *const chars[2] = { "Unison", "Liquid" };
    static float blk[2 * 128];
    for (int c = 0; c < 2; c++) {
        vt_t *vt = dsp_init(VT_SAMPLE_RATE);
        dsp_set_param(vt, "engine", "Spectral"); dsp_set_param(vt, "sp_character", chars[c]); dsp_set_param(vt, "sp_harmony", "7th");
        dsp_set_param(vt, "sp_resolution", "1"); dsp_set_param(vt, "sp_color", "1"); dsp_set_param(vt, "sp_detune", "1");
        const int nb = 2000;
        clock_t t0 = clock();
        for (int bn = 0; bn < nb; bn++) {
            for (int i = 0; i < 128; i++) blk[2 * i] = blk[2 * i + 1] = 0.3f * tone(150.0, bn * 128 + i, 6, VT_SAMPLE_RATE);
            dsp_process_block_f(vt, blk, 128);
        }
        const double us = 1e6 * (double)(clock() - t0) / CLOCKS_PER_SEC / nb;
        printf("  Spectral, %s x 4 voices, Resolution 100 %%: %.0f us per 128-frame block (native)\n", chars[c], us);
        CHECK(SP_SANITIZED || us < 600.0);
        dsp_cleanup(vt);
    }
}

static void test_spectral_bank(void)
{
    /* the Spectral bank holds the presets that run Spectral, the Presets page lists it while the engine is Spectral, and
     * choosing one loads it over Spectral's defaults */
    char b[256];
    rsbank_t *sb = rsbank_load_engine("spectral", "tests/fixtures/sp_default", NULL);
    CHECK(sb && sb->count[0] == 2);
    if (!sb || sb->count[0] != 2) { rsbank_free(sb); return; }
    CHECK(strcmp(sb->e[0][0].name, "Alpha Spectral") == 0 && strcmp(sb->e[0][1].name, "beta Spectral") == 0);
    vt_t *vt = dsp_init(VT_SAMPLE_RATE);
    CHECK(dsp_set_sp_bank(vt, sb) == 0);
    dsp_set_param(vt, "engine", "Spectral");
    CHECK(dsp_get_param(vt, "rs_preset_count", b, sizeof b) > 0 && strcmp(b, "2") == 0);
    CHECK(dsp_set_param(vt, "rs_preset", "0") == 0);
    CHECK(dsp_get_param(vt, "sp_character", b, sizeof b) > 0 && strcmp(b, "Droid") == 0);
    CHECK(dsp_get_param(vt, "sp_harmony", b, sizeof b) > 0 && strcmp(b, "5th") == 0);
    CHECK(dsp_get_param(vt, "sp_freeze", b, sizeof b) > 0 && strcmp(b, "1/8") == 0);
    CHECK(dsp_get_param(vt, "preset_name", b, sizeof b) > 0 && strcmp(b, "Alpha Spectral") == 0);
    CHECK(dsp_set_param(vt, "rs_preset", "1") == 0);                                     /* nothing of the last preset stays */
    CHECK(dsp_get_param(vt, "sp_character", b, sizeof b) > 0 && strcmp(b, "Liquid") == 0);
    CHECK(dsp_get_param(vt, "sp_harmony", b, sizeof b) > 0 && strcmp(b, "Off") == 0);
    CHECK(dsp_get_param(vt, "sp_freeze", b, sizeof b) > 0 && strcmp(b, "Off") == 0);
    CHECK(dsp_get_param(vt, "sp_formant", b, sizeof b) > 0 && atof(b) == 0.0);
    dsp_set_param(vt, "engine", "Mangler");                                              /* another engine: not this bank */
    CHECK(dsp_get_param(vt, "rs_preset_count", b, sizeof b) > 0 && strcmp(b, "0") == 0);
    dsp_cleanup(vt);                                                                     /* frees the bank */
}

static void test_spectral_hold_scale(void)
{
    /* Hold Scale (on by default) keeps Spectral's Root and Scale when a preset loads (the converted Evoke presets all
     * say C Minor), from the Presets page and from My Presets after load; Off takes the preset's */
    char b[64];
    rsbank_t *sb = rsbank_load_engine("spectral", "tests/fixtures/sp_default", NULL);
    vt_t *vt = dsp_init(VT_SAMPLE_RATE);
    CHECK(sb && dsp_set_sp_bank(vt, sb) == 0);
    dsp_set_param(vt, "engine", "Spectral");
    dsp_set_param(vt, "sp_root", "D");
    dsp_set_param(vt, "sp_scale", "Major");
    CHECK(dsp_set_param(vt, "rs_preset", "0") == 0);                                     /* Alpha says C Minor */
    CHECK(dsp_get_param(vt, "sp_character", b, sizeof b) > 0 && strcmp(b, "Droid") == 0);  /* the preset loaded... */
    CHECK(dsp_get_param(vt, "sp_root", b, sizeof b) > 0 && strcmp(b, "D") == 0);           /* ...Root and Scale did not */
    CHECK(dsp_get_param(vt, "sp_scale", b, sizeof b) > 0 && strcmp(b, "Major") == 0);
    CHECK(dsp_set_param(vt, "rs_preset", "1") == 0);                                     /* beta says nothing: still kept */
    CHECK(dsp_get_param(vt, "sp_root", b, sizeof b) > 0 && strcmp(b, "D") == 0);
    CHECK(dsp_get_param(vt, "sp_scale", b, sizeof b) > 0 && strcmp(b, "Major") == 0);
    {
        static float l[VT_SAMPLE_RATE + 4096];
        float blk[2 * 128];
        for (int i = 0; i < (int)(sizeof l / sizeof l[0]) / 128; i++) {                  /* the module has been running */
            for (int j = 0; j < 256; j++) blk[j] = 0.0f;
            dsp_process_block_f(vt, blk, 128);
        }
        CHECK(dsp_set_param(vt, "state", "{\"engine\":\"Spectral\",\"sp_root\":\"F\",\"sp_scale\":\"Minor\",\"sp_shape\":0.7}") == 0);
        CHECK(dsp_get_param(vt, "sp_shape", b, sizeof b) > 0 && fabs(atof(b) - 0.7) < 1e-4);
        CHECK(dsp_get_param(vt, "sp_root", b, sizeof b) > 0 && strcmp(b, "D") == 0);
    }
    dsp_set_param(vt, "hm_scale_hold", "Off");                                           /* Off: the preset's own */
    CHECK(dsp_set_param(vt, "rs_preset", "0") == 0);
    CHECK(dsp_get_param(vt, "sp_root", b, sizeof b) > 0 && strcmp(b, "C") == 0);
    CHECK(dsp_get_param(vt, "sp_scale", b, sizeof b) > 0 && strcmp(b, "Minor") == 0);
    dsp_cleanup(vt);
}

static void test_spectral_autolevel(void)
{
    /* Auto Level: a quiet voice and a loud one land near -17 dBFS RMS (level with Robot and Resynth), peaks under the
     * output limiter's ceiling, whatever Volume says; the bare engine (the calibration's) is not levelled */
    static float blk[2 * 128];
    double got[2];
    const float amp[2] = { 0.06f, 0.5f };                            /* ~-32 (a soft voice on the Move's mic) and ~-14 dBFS RMS in */
    for (int c = 0; c < 2; c++) {
        vt_t *vt = dsp_init(VT_SAMPLE_RATE);
        dsp_set_param(vt, "engine", "Spectral");
        if (c == 1) dsp_set_param(vt, "sp_volume", "-12");
        double ms = 0.0, pk = 0.0;
        long n = 0, pos = 0;
        const int nb = 4 * VT_SAMPLE_RATE / 128;
        for (int b = 0; b < nb; b++) {
            for (int i = 0; i < 128; i++, pos++) blk[2 * i] = blk[2 * i + 1] = amp[c] * tone(196.0, (int)pos, 8, VT_SAMPLE_RATE);
            dsp_process_block_f(vt, blk, 128);
            if (b > nb / 2)
                for (int i = 0; i < 128; i++) {
                    const double m = 0.5 * (blk[2 * i] + blk[2 * i + 1]);
                    ms += m * m; n++;
                    pk = fmax(pk, fmax(fabs(blk[2 * i]), fabs(blk[2 * i + 1])));
                }
        }
        got[c] = 10.0 * log10(ms / (double)n);
        printf("  Spectral Auto Level: in %.0f dBFS -> out %.1f dBFS RMS, peak %.1f\n", 20.0 * log10(amp[c] * 0.42), got[c], 20.0 * log10(pk));
        CHECK(got[c] > -21.0 && got[c] < -14.0);
        CHECK(pk <= (double)VT_OUTPUT_CEIL + 1e-4);
        dsp_cleanup(vt);
    }
    CHECK(fabs(got[0] - got[1]) < 3.0);                              /* 18 dB apart in, Volume -12: about level out */
    sp_t *s = (sp_t *)calloc(1, sizeof *s);                          /* the bare engine: off */
    if (s) { sp_init(s, (float)VT_SAMPLE_RATE); CHECK(s->autolevel == 0); free(s); }
}

static void test_spectral_gate_hold(void)
{
    /* The voice gate in the engines: open at Mic Gate (-42 dBFS RMS), it holds through a soft tail within 9 dB under it,
     * but only for ~1 s, so room noise cannot latch it open; from closed, that soft level does not open it */
    static float blk[2 * 128];
    vt_t *vt = dsp_init(VT_SAMPLE_RATE);
    dsp_set_param(vt, "engine", "Spectral");
    const double loud = pow(10.0, -24.0 / 20.0), soft = pow(10.0, -47.0 / 20.0);   /* sine RMS */
    const double len[4] = { 0.5, 0.5, 2.0, 0.5 };                                  /* s: loud, soft, soft on, soft on */
    double ms[4];
    long pos = 0;
    for (int part = 0; part < 4; part++) {
        const double amp = (part == 0 ? loud : soft) * sqrt(2.0);
        const int nb = (int)(len[part] * VT_SAMPLE_RATE / 128);
        double acc = 0.0;
        long n = 0;
        for (int b = 0; b < nb; b++) {
            for (int i = 0; i < 128; i++, pos++)
                blk[2 * i] = blk[2 * i + 1] = (float)(amp * sin(2.0 * 3.14159265358979 * 220.0 * (double)pos / VT_SAMPLE_RATE));
            dsp_process_block_f(vt, blk, 128);
            if (b > nb / 2)
                for (int i = 0; i < 256; i++) { acc += (double)blk[i] * blk[i]; n++; }
        }
        ms[part] = 10.0 * log10(acc / (double)n + 1e-20);
    }
    printf("  engine gate: loud %.1f, soft tail %.1f, after 1 s %.1f dBFS\n", ms[0], ms[1], ms[3]);
    CHECK(ms[1] > ms[0] - 30.0);                                     /* the tail carries on (as soft as it went in, 23 dB) */
    CHECK(ms[3] < ms[0] - 30.0);                                     /* and the gate does close */
    dsp_cleanup(vt);
}

static void test_spectral_release(void)
{
    /* A mic with its own noise gate cut sung notes to a bit or two of noise in under 50 ms (the Move, 2026-12-08): the note
     * fades over the release, still the note (not Breath's hiss), instead of stopping dead */
    sp_t *s = (sp_t *)calloc(1, sizeof *s);
    if (!s) return;
    sp_init(s, (float)VT_SAMPLE_RATE);
    static float tail[2048];
    const int period = 294, half = VT_SAMPLE_RATE / 2;               /* 150 Hz; 0.5 s sung, then 0.5 s gated */
    uint32_t rng = 777u;
    double before = 0.0, early = 0.0, late = 0.0;
    long nb = 0, ne = 0, nl = 0;
    for (long i = 0; i < 2L * half; i++) {
        const int on = i < half;
        rng = rng * 1664525u + 1013904223u;
        const float x = on ? 0.3f * tone(150.0, (int)i, 8, VT_SAMPLE_RATE) : (float)((int)(rng >> 30) - 2) / 32768.0f;
        float l, r;
        sp_tick(s, x, on ? (float)period : 0.0f, &l, &r);
        const long t = i - half;
        if (on && t >= -4410) { before += (double)l * l; nb++; }
        if (t >= 441 && t < 1764) { early += (double)l * l; ne++; }    /* 10 .. 40 ms after the cut */
        if (t >= 17640 && t < 22050) { late += (double)l * l; nl++; }  /* 400 .. 500 ms */
        if (t >= 0 && t < 2048) tail[t] = l;
    }
    double ab = 0.0, aa = 1e-30, bb = 1e-30;
    for (int i = 441 + period; i < 1764; i++) { ab += (double)tail[i] * tail[i - period]; aa += (double)tail[i] * tail[i]; bb += (double)tail[i - period] * tail[i - period]; }
    const double db_b = 10.0 * log10(before / (double)nb + 1e-30), db_e = 10.0 * log10(early / (double)ne + 1e-30),
                 db_l = 10.0 * log10(late / (double)nl + 1e-30), per = ab / sqrt(aa * bb);
    printf("  release: note %.1f dB, 10-40 ms after a gated cut %.1f dB (periodicity %.2f), 400-500 ms %.1f dB\n", db_b, db_e, per, db_l);
    CHECK(db_e > db_b - 15.0);                                       /* it fades ... */
    CHECK(per > 0.5);                                                /* ... as the note */
    CHECK(db_l < db_b - 50.0);                                       /* ... and is gone */
    free(s);
}

static void test_engine_gate_tail(void)
{
    /* Resynth and Mangler: a sung note cut by the mic's own gate to a bit or two of noise ends on the release (the input
     * carries on as a loop of its last periods, fading 60 dB in 250 ms), and is gone half a second later */
    static float blk[2 * 128];
    static const char *const eng[2] = { "Resynth", "Mangler" };
    for (int e = 0; e < 2; e++) {
        vt_t *vt = dsp_init(VT_SAMPLE_RATE);
        dsp_set_param(vt, "engine", eng[e]);
        uint32_t rng = 99u;
        const long half = (long)(0.6 * VT_SAMPLE_RATE);
        double before = 0.0, early = 0.0, late = 0.0;
        long nb = 0, ne = 0, nl = 0, pos = 0;
        for (int b = 0; b < (int)(2 * half / 128); b++) {
            for (int i = 0; i < 128; i++, pos++) {
                rng = rng * 1664525u + 1013904223u;
                const float x = pos < half ? 0.3f * tone(150.0, (int)pos, 8, VT_SAMPLE_RATE) : (float)((int)(rng >> 30) - 2) / 32768.0f;
                blk[2 * i] = blk[2 * i + 1] = x;
            }
            dsp_process_block_f(vt, blk, 128);
            for (int i = 0; i < 128; i++) {
                const long t = pos - 128 + i - half;
                const double y = 0.5 * ((double)blk[2 * i] + blk[2 * i + 1]);
                if (t >= -8820 && t < 0) { before += y * y; nb++; }
                if (t >= 1764 && t < 3528) { early += y * y; ne++; }  /* 40 .. 80 ms after the cut */
                if (t >= 17640 && t < 22050) { late += y * y; nl++; } /* 400 .. 500 ms */
            }
        }
        const double db_b = 10.0 * log10(before / (double)nb + 1e-30), db_e = 10.0 * log10(early / (double)ne + 1e-30),
                     db_l = 10.0 * log10(late / (double)nl + 1e-30);
        printf("  %s gate tail: note %.1f dB, 40-80 ms after a gated cut %.1f dB, 400-500 ms %.1f dB\n", eng[e], db_b, db_e, db_l);
        CHECK(db_e > db_b - 25.0);
        CHECK(db_l < db_b - 50.0);
        dsp_cleanup(vt);
    }
}

static void test_spectral_lost_pitch(void)
{
    /* The tracker losing a sung note (t0 = 0 on a low, periodic frame) keeps the note sounding; a hissy frame goes to
     * Breath's noise. Measured as the output's correlation with itself one period back. */
    sp_t *s = (sp_t *)calloc(1, sizeof *s);
    if (!s) return;
    sp_init(s, (float)VT_SAMPLE_RATE);
    static float out[8192];
    const int period = 294;                                          /* 150 Hz */
    uint32_t rng = 12345u;
    double corr[3];
    long pos = 0;
    for (int part = 0; part < 3; part++) {                           /* tracked, lost, hiss */
        for (int i = 0; i < VT_SAMPLE_RATE / 2; i++, pos++) {
            rng = rng * 1664525u + 1013904223u;
            const float x = part < 2 ? 0.3f * tone(150.0, (int)pos, 8, VT_SAMPLE_RATE) : 0.2f * ((float)(rng >> 8) / 8388608.0f - 1.0f);
            float l, r;
            sp_tick(s, x, part == 0 ? (float)period : 0.0f, &l, &r);
            if (i >= VT_SAMPLE_RATE / 2 - 8192) out[i - (VT_SAMPLE_RATE / 2 - 8192)] = l;
        }
        double ab = 0.0, aa = 1e-20, bb = 1e-20;
        for (int i = period; i < 8192; i++) { ab += (double)out[i] * out[i - period]; aa += (double)out[i] * out[i]; bb += (double)out[i - period] * out[i - period]; }
        corr[part] = ab / sqrt(aa * bb);
    }
    printf("  lost pitch: periodicity tracked %.2f, lost %.2f, hiss %.2f\n", corr[0], corr[1], corr[2]);
    CHECK(corr[0] > 0.8 && corr[1] > 0.8);
    CHECK(fabs(corr[2]) < 0.3);
    /* a far-off pitch: a 60 ms blip two octaves up is ignored, one that lasts is followed; from a hissy frame, never */
    sp_init(s, (float)VT_SAMPLE_RATE);
    float l, r;
    for (int i = 0; i < VT_SAMPLE_RATE / 2; i++) sp_tick(s, 0.3f * tone(150.0, i, 8, VT_SAMPLE_RATE), (float)period, &l, &r);
    const float low = s->midi_in;
    float top = low;
    for (int i = 0; i < VT_SAMPLE_RATE * 6 / 100; i++) { sp_tick(s, 0.3f * tone(150.0, i, 8, VT_SAMPLE_RATE), (float)period / 4.0f, &l, &r); top = fmaxf(top, s->midi_in); }
    CHECK(fabsf(top - low) < 0.5f);
    for (int i = 0; i < VT_SAMPLE_RATE / 10; i++) sp_tick(s, 0.3f * tone(150.0, i, 8, VT_SAMPLE_RATE), (float)period, &l, &r);
    for (int i = 0; i < VT_SAMPLE_RATE * 3 / 10; i++) sp_tick(s, 0.3f * tone(600.0, i, 3, VT_SAMPLE_RATE), (float)period / 4.0f, &l, &r);
    CHECK(fabsf(s->midi_in - (low + 24.0f)) < 0.5f);                   /* it lasted: a real leap */
    for (int i = 0; i < VT_SAMPLE_RATE / 20; i++) sp_tick(s, 0.3f * tone(150.0, i, 8, VT_SAMPLE_RATE), (float)period, &l, &r);
    CHECK(fabsf(s->midi_in - low) < 0.5f);                             /* and downward within 50 ms */
    for (int i = 0; i < VT_SAMPLE_RATE * 3 / 10; i++) sp_tick(s, 0.3f * tone(600.0, i, 3, VT_SAMPLE_RATE), (float)period / 4.0f, &l, &r);
    for (int i = 0; i < VT_SAMPLE_RATE / 2; i++) {
        rng = rng * 1664525u + 1013904223u;
        sp_tick(s, 0.2f * ((float)(rng >> 8) / 8388608.0f - 1.0f), (float)period, &l, &r);
    }
    CHECK(fabsf(s->midi_in - (low + 24.0f)) < 0.5f);
    free(s);
}

static void test_spectral_demo(void)
{
    /* Demo in Spectral steps through the first Default presets and gives the player's own sound back */
    rsbank_t *sb = rsbank_load_engine("spectral", "tests/fixtures/sp_default", NULL);
    vt_t *vt = dsp_init(VT_SAMPLE_RATE);
    CHECK(dsp_set_sp_bank(vt, sb) == 0);
    dsp_set_param(vt, "engine", "Spectral");
    dsp_set_param(vt, "sp_pitch", "3");
    dsp_set_bpm(vt, 240.0f);                                                             /* a 4-bar step is 4 s */
    CHECK(dsp_set_param(vt, "demo", "On") == 0);
    float blk[2 * 128];
    char b[64];
    int saw_droid = 0, saw_liquid = 0;
    for (int bn = 0; bn < 2500; bn++) {
        for (int i = 0; i < 256; i++) blk[i] = 0.0f;
        dsp_process_block_f(vt, blk, 128);
        dsp_get_param(vt, "sp_character", b, sizeof b);
        saw_droid |= strcmp(b, "Droid") == 0;
        saw_liquid |= strcmp(b, "Liquid") == 0;
        for (int i = 0; i < 256; i++) CHECK(isfinite(blk[i]));
    }
    CHECK(saw_droid && saw_liquid);
    CHECK(dsp_set_param(vt, "demo", "Off") == 0);
    dsp_process_block_f(vt, blk, 128);
    dsp_get_param(vt, "sp_pitch", b, sizeof b);
    CHECK(atof(b) == 3.0);
    dsp_get_param(vt, "sp_character", b, sizeof b);
    CHECK(strcmp(b, "Unison") == 0);
    dsp_cleanup(vt);
}

static void test_spectral_factory(void)
{
    /* the shipped bank (src/presets, "Sp - *"): twenty presets, each loads and plays finite, sounding and under the ceiling */
    static float out[VT_SAMPLE_RATE], outr[VT_SAMPLE_RATE];
    rsbank_t *sb = rsbank_load_engine("spectral", "src/presets", NULL);
    CHECK(sb && sb->count[0] == 20);
    if (!sb) return;
    const int n = sb->count[0];
    vt_t *vt = dsp_init(VT_SAMPLE_RATE);
    CHECK(dsp_set_sp_bank(vt, sb) == 0);
    dsp_set_param(vt, "engine", "Spectral");
    const uint8_t on[3] = { 0x90, 60, 100 }, on2[3] = { 0x90, 67, 100 };
    dsp_handle_midi(vt, on, 3);                                                          /* for the MIDI Pads one */
    dsp_handle_midi(vt, on2, 3);
    for (int i = 0; i < n; i++) {
        char v[16], name[128];
        snprintf(v, sizeof v, "%d", i);
        CHECK(dsp_set_param(vt, "rs_preset", v) == 0);
        dsp_get_param(vt, "preset_name", name, sizeof name);
        CHECK(strncmp(name, "Sp - ", 5) == 0);
        mg_run(vt, 196.0, 0.25f, VT_SAMPLE_RATE, out, outr);
        int ok = 1;
        for (int k = 0; k < VT_SAMPLE_RATE; k++)
            ok &= isfinite(out[k]) && isfinite(outr[k]) && fabsf(out[k]) <= VT_OUTPUT_CEIL + 1e-4f && fabsf(outr[k]) <= VT_OUTPUT_CEIL + 1e-4f;
        const double lv = rms_of(out + VT_SAMPLE_RATE / 2, VT_SAMPLE_RATE / 2);
        if (!ok || !(lv > 3e-4)) printf("  %s: rms %.4f%s\n", name, lv, ok ? "" : ", out of range");
        CHECK(ok && lv > 3e-4);
    }
    dsp_cleanup(vt);
}
