/* Copyright (c) 2026 Mathew Taylor — Licensed under GPL-3.0-only */
/* Params and presets without text (dsp_set_value, patches) and the numeric pitch readout. */

/* A sung-ish saw at `hz`, run through the engine; returns the sum of |output|. */
static double patch_run(vt_t *vt, float hz, int blocks, float *keep, int keep_len)
{
    double sum = 0.0, phase = 0.0;
    float lr[2 * 128];
    int at = 0;
    for (int b = 0; b < blocks; b++) {
        for (int i = 0; i < 128; i++) {
            lr[2 * i] = lr[2 * i + 1] = (float)(0.3 * (2.0 * phase - 1.0));
            phase += hz / VT_SAMPLE_RATE;
            if (phase >= 1.0) phase -= 1.0;
        }
        dsp_process_block_f(vt, lr, 128);
        for (int i = 0; i < 2 * 128; i++) {
            sum += fabs((double)lr[i]);
            if (keep && at < keep_len) keep[at++] = lr[i];
        }
    }
    return sum;
}

static void test_set_value(void)
{
    /* a number does what its text does, for every saved param, before and after the first second */
    static char sa[8192], sb[8192];
    vt_t *a = dsp_init(VT_SAMPLE_RATE), *b = dsp_init(VT_SAMPLE_RATE);
    for (int warm = 0; warm < 2; warm++) {
        for (int id = 0; id < VT_P_COUNT; id++) {
            const vt_param_def *d = dsp_param_def(id);
            if (d->transient || id == VT_P_ENGINE) continue;
            const float v = d->type == VT_PTYPE_ENUM ? (float)((id + warm) % d->num_options)
                                                     : d->min + (d->max - d->min) * (warm ? 0.25f : 0.75f);
            char text[32];
            if (d->type == VT_PTYPE_ENUM) snprintf(text, sizeof text, "%s", d->options[(int)v]);
            else snprintf(text, sizeof text, "%.9g", (double)v);
            CHECK(dsp_set_param(a, d->key, text) == 0);
            CHECK(dsp_set_value(b, id, v) == 0);
        }
        CHECK(dsp_get_param(a, "state", sa, sizeof sa) > 0 && dsp_get_param(b, "state", sb, sizeof sb) > 0);
        CHECK(strcmp(sa, sb) == 0);
        patch_run(a, 220.0f, VT_SAMPLE_RATE / 128 + 2, NULL, 0);
        patch_run(b, 220.0f, VT_SAMPLE_RATE / 128 + 2, NULL, 0);
    }
    /* clamping, rounding, and what it refuses */
    CHECK(dsp_set_value(a, VT_P_MIX, 7.0f) == 0 && dsp_get_param(a, "mix", sa, sizeof sa) > 0 && atof(sa) == 1.0);
    CHECK(dsp_set_value(a, VT_P_MODE, 999.0f) == 0 && dsp_get_param(a, "mode", sa, sizeof sa) > 0 && strcmp(sa, "Double") == 0);
    CHECK(dsp_set_value(a, VT_P_MODE, 0.6f) == 0 && dsp_get_param(a, "mode", sa, sizeof sa) > 0 && strcmp(sa, "Snap") == 0);
    CHECK(dsp_set_value(a, -1, 0.0f) == -1 && dsp_set_value(a, VT_P_COUNT, 0.0f) == -1 && dsp_set_value(NULL, VT_P_MIX, 0.0f) == -1);
    CHECK(dsp_set_value(a, VT_P_MIX, NAN) == -1 && dsp_set_value(a, VT_P_MIX, INFINITY) == -1);
    CHECK(dsp_set_value(a, VT_P_ENGINE, 1.0f) == -1 && dsp_set_value(a, VT_P_RS_BANK, 0.0f) == -1 && dsp_set_value(a, VT_P_RS_PRESET, 0.0f) == -1);
    /* a hand on Key or Scale carries to the other engines, as through text */
    dsp_set_param(a, "engine", "Spectral");
    CHECK(dsp_set_value(a, VT_P_SP_ROOT, 2.0f) == 0 && dsp_set_value(a, VT_P_SP_SCALE, 2.0f) == 0);   /* D Minor */
    CHECK(dsp_get_param(a, "key", sa, sizeof sa) > 0 && strcmp(sa, "D") == 0);
    CHECK(dsp_get_param(a, "hm_key", sa, sizeof sa) > 0 && strcmp(sa, "D") == 0);
    CHECK(dsp_get_param(a, "hm_scale", sa, sizeof sa) > 0 && strcmp(sa, "Minor") == 0);
    dsp_cleanup(a);
    dsp_cleanup(b);
}

static void test_patches(void)
{
    /* every shipped preset: captured off one instance and applied to another, it reads back and sounds the same */
    static float out_a[32768], out_b[32768];
    static char sa[8192], sb[8192];
    const long before = g_live_allocs;
    const char *const engines[3] = { "Resynth", "Mangler", "Spectral" };
    vt_patch_t *patch = (vt_patch_t *)malloc(dsp_patch_size());
    CHECK(patch != NULL);
    for (int e = 0; e < 3; e++) {
        int count = 1;
        for (int i = 0; i < count; i++) {
            vt_t *a = dsp_init(VT_SAMPLE_RATE), *b = dsp_init(VT_SAMPLE_RATE);
            CHECK(dsp_set_rs_bank(a, rsbank_load_engine("resynth", "src/presets", NULL)) == 0);
            CHECK(dsp_set_mg_bank(a, rsbank_load_engine("mangler", "src/presets", NULL)) == 0);
            CHECK(dsp_set_sp_bank(a, rsbank_load_engine("spectral", "src/presets", NULL)) == 0);
            dsp_set_param(a, "engine", engines[e]);
            CHECK(dsp_get_param(a, "rs_preset_count", sa, sizeof sa) > 0);
            count = atoi(sa);
            CHECK(count > 0);
            char index[16];
            snprintf(index, sizeof index, "%d", i);
            CHECK(dsp_set_param(a, "rs_preset", index) == 0);
            dsp_patch_capture(a, patch);
            CHECK(dsp_patch_value(patch, VT_P_ENGINE) == (float)(e == 2 ? VT_ENGINE_SPECTRAL : e ? VT_ENGINE_MANGLER : VT_ENGINE_RESYNTH));
            /* the target held something else: nothing of it stays */
            dsp_set_param(b, "mg_chords", "50,57;;;;;;;");
            dsp_set_param(b, "mode", "Walkie");
            dsp_set_param(b, "char1", "0.9");
            dsp_patch_apply(b, patch);
            CHECK(dsp_get_param(a, "state", sa, sizeof sa) > 0 && dsp_get_param(b, "state", sb, sizeof sb) > 0);
            char *place = strstr(sa, ",\"rs_bank\":");          /* only the Presets page's place differs */
            if (place) { place[0] = '}'; place[1] = '\0'; }
            CHECK(strcmp(sa, sb) == 0);
            vt_t *c = dsp_init(VT_SAMPLE_RATE);
            dsp_patch_apply(c, patch);
            patch_run(a, 196.0f, 128, out_a, 32768);
            patch_run(c, 196.0f, 128, out_b, 32768);
            CHECK(memcmp(out_a, out_b, sizeof out_a) == 0);
            dsp_cleanup(a);
            dsp_cleanup(b);
            dsp_cleanup(c);
        }
    }
    {   /* a converted Spectral preset's own voices, EQ and movement travel in the patch */
        vt_t *a = dsp_init(VT_SAMPLE_RATE), *b = dsp_init(VT_SAMPLE_RATE);
        dsp_set_param(a, "engine", "Spectral");
        dsp_set_param(a, "sp_harmony", "Preset");
        CHECK(dsp_set_param(a, "sp_voices", "0,-1,1,0,0;7,0,0.5,-0.75,1") == 0);
        CHECK(dsp_set_param(a, "sp_eq", "0,0,-24,12.5") == 0);
        CHECK(dsp_set_param(a, "sp_mod", "L,4,0.5,0,0.25;R,0,formant,12,1") == 0);
        dsp_patch_capture(a, patch);
        dsp_patch_apply(b, patch);
        CHECK(dsp_get_param(a, "state", sa, sizeof sa) > 0 && dsp_get_param(b, "state", sb, sizeof sb) > 0);
        CHECK(strstr(sb, "\"sp_mod\":\"L,4,0.5,0,0.25;R,0,formant,12,1\"") != NULL && strcmp(sa, sb) == 0);
        patch_run(a, 196.0f, 128, out_a, 32768);
        patch_run(b, 196.0f, 128, out_b, 32768);
        CHECK(memcmp(out_a, out_b, sizeof out_a) == 0);
        dsp_cleanup(a);
        dsp_cleanup(b);
    }
    free(patch);
    CHECK(dsp_patch_value(NULL, VT_P_MIX) == 0.0f);
    CHECK(g_live_allocs == before);
}

static void test_pitch_status(void)
{
    vt_t *vt = dsp_init(VT_SAMPLE_RATE);
    float f0 = -1.0f, target = -1.0f, cents = -1.0f;
    dsp_get_pitch_status(vt, &f0, &target, &cents);
    CHECK(f0 == 0.0f && target == 0.0f && cents == 0.0f);
    dsp_set_param(vt, "mode", "HardTune");
    patch_run(vt, 226.0f, 200, NULL, 0);                 /* between A3 and A#3 */
    dsp_get_pitch_status(vt, &f0, &target, &cents);
    CHECK(fabsf(f0 - 226.0f) < 3.0f && target > 0.0f && fabsf(cents) > 0.0f && fabsf(cents) <= 100.0f);
    char b[32];                                          /* the same numbers as the text readouts */
    CHECK(dsp_get_param(vt, "pitch", b, sizeof b) > 0 && fabs(atof(b) - f0) < 0.06);
    CHECK(dsp_get_param(vt, "target", b, sizeof b) > 0 && fabs(atof(b) - target) < 0.06);
    CHECK(dsp_get_param(vt, "cents", b, sizeof b) > 0 && fabs(atof(b) - cents) < 0.6);
    dsp_get_pitch_status(vt, NULL, NULL, NULL);
    dsp_get_pitch_status(NULL, &f0, NULL, NULL);
    CHECK(f0 == 0.0f);
    dsp_cleanup(vt);
}
