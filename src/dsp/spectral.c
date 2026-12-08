/* Copyright (c) 2026 Mathew Taylor — Licensed under GPL-3.0-only */
/* Spectral: an LPC vocoder with a synth carrier (see spectral.h). */
#include "spectral.h"
#include "cher.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SP_PI 3.14159265358979f
#define SP_NB (SP_N / 2 + 1)
/* The EQ's law (lab-calibrated; overridable to calibrate): the slope below -12 dB, and the smoothing (Hz) at
 * Resolution 0, 0.1, 0.25, 0.4, 0.5, 0.75, 1 */
/* Auto Level: -17 dBFS RMS (Robot and Resynth land there), peaks under -6.1 dBFS (TINYVOICE_OUTPUT_HEADROOM) */
#define SP_LEVEL_TARGET_MS 0.0200f
#define SP_RELEASE_DB_S 240.0f /* the release: the envelope falls at most this fast (60 dB in 250 ms) */
#define SP_LEVEL_PEAK 0.40f     /* -8 dBFS: the levelled typical peaks are held to this; the output limiter takes outliers */

#ifndef SP_EQ_KNEE
#define SP_EQ_KNEE 4.0f
#endif
#ifndef SP_EQ_SIG
#define SP_EQ_SIG 2200.0f, 1380.0f, 680.0f, 380.0f, 300.0f, 105.0f, 66.0f
#endif

static float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

static uint32_t xs32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}
static float frand(uint32_t *s) { return (float)(xs32(s) >> 8) * (2.0f / 16777216.0f) - 1.0f; }   /* -1..1 */

int sp_family(int c)
{
    return c <= SP_ORACLE ? SP_FAM_NATURAL : c <= SP_MECHA ? SP_FAM_SYNTHETIC : SP_FAM_TEXTURE;
}

int sp_harmony_offsets(int h, float *st)
{
    static const float k_off[SP_HARM_COUNT][SP_VOICES] = {
        { 0 }, { 0, 12 }, { 0, 7 }, { 0, 7, 12 }, { 0, 4, 7 }, { 0, 3, 7 }, { 0, 4, 7, 10 }, { 0 }, { 0 } };
    static const int k_n[SP_HARM_COUNT] = { 1, 2, 2, 3, 3, 3, 4, 0, 1 };     /* (Preset: its own voices, else one) */
    if (h < 0 || h >= SP_HARM_COUNT) h = 0;
    for (int i = 0; i < k_n[h]; i++) st[i] = k_off[h][i];
    return k_n[h];
}

int sp_voices_parse(const char *text, sp_pv *pv, int *n)
{
    sp_pv t[SP_VOICES];
    int count = 0;
    const char *p = text ? text : "";
    while (*p) {
        float f[5];
        for (int i = 0; i < 5; i++) {
            char *end;
            f[i] = strtof(p, &end);
            if (end == p || !isfinite(f[i]) || (i < 4 && *end != ',')) return -1;
            p = i < 4 ? end + 1 : end;
        }
        if (count >= SP_VOICES || (*p && *p != ';')) return -1;
        t[count].interval = clampf(f[0], -24.0f, 24.0f);
        t[count].octave = clampf(f[1], -2.0f, 2.0f);
        t[count].level = clampf(f[2], 0.0f, 2.0f);
        t[count].pan = clampf(f[3], -1.0f, 1.0f);
        t[count].fixed = f[4] > 0.5f;
        count++;
        if (*p == ';') p++;
    }
    for (int i = 0; i < count; i++) pv[i] = t[i];
    *n = count;
    return 0;
}

int sp_voices_format(const sp_pv *pv, int n, char *buf, int buf_len)
{
    int o = 0;
    if (buf_len <= 0) return -1;
    buf[0] = '\0';
    for (int i = 0; i < n && i < SP_VOICES; i++) {
        const int w = snprintf(buf + o, (size_t)(buf_len - o), "%s%g,%g,%g,%g,%d", i ? ";" : "",
                               (double)pv[i].interval, (double)pv[i].octave, (double)pv[i].level, (double)pv[i].pan, pv[i].fixed);
        if (w < 0 || w >= buf_len - o) return -1;
        o += w;
    }
    return o;
}

int sp_eq_parse(const char *text, float *db)
{
    float t[SP_EQ_BANDS] = { 0 };
    const char *p = text ? text : "";
    for (int i = 0; *p; i++) {
        char *end;
        const float f = strtof(p, &end);
        if (i >= SP_EQ_BANDS || end == p || !isfinite(f) || (*end && *end != ',')) return -1;
        t[i] = clampf(f, -24.0f, 24.0f);
        p = *end ? end + 1 : end;
    }
    for (int i = 0; i < SP_EQ_BANDS; i++) db[i] = t[i];
    return 0;
}

int sp_eq_format(const float *db, char *buf, int buf_len)
{
    int last = SP_EQ_BANDS - 1, o = 0;
    if (buf_len <= 0) return -1;
    buf[0] = '\0';
    while (last >= 0 && db[last] == 0.0f) last--;
    for (int i = 0; i <= last; i++) {
        const int w = snprintf(buf + o, (size_t)(buf_len - o), "%s%g", i ? "," : "", (double)(roundf(db[i] * 10.0f) / 10.0f));
        if (w < 0 || w >= buf_len - o) return -1;
        o += w;
    }
    return o;
}

/* ---------------------------------------------------------------- movement (sp_mod) */

static const char *const k_md_name[SP_MD_SOURCE] = {
    "shape", "color", "formant", "res", "tilt", "width", "blur", "breath", "mix", "detune", "pitch", "eqoff", "eqscale",
    "v1lvl", "v2lvl", "v3lvl", "v4lvl", "v1pan", "v2pan", "v3pan", "v4pan",
    "v1oct", "v2oct", "v3oct", "v4oct", "v1int", "v2int", "v3int", "v4int" };

/* one number of a record, then ',' (or, last, ';' / the end) */
static int rd(const char **pp, float *v, int last)
{
    char *e;
    const float f = strtof(*pp, &e);
    if (e == *pp || !isfinite(f)) return -1;
    if (last ? (*e && *e != ';') : *e != ',') return -1;
    *v = f;
    *pp = last ? e : e + 1;
    return 0;
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* out NULL: only check (so nothing large sits on the stack and a bad text changes nothing) */
static int mod_parse(const char *text, sp_mod *out)
{
    int n_src = 0, n_route = 0, need = 0;
    const char *p = text ? text : "";
    if (out) { memset(out, 0, sizeof *out); out->eq_scale = 1.0f; }
    while (*p) {
        const char kind = *p++;
        if (*p++ != ',') return -1;
        float f[4];
        if (kind == 'L' || kind == 'C' || kind == 'F' || kind == 'M') {
            if (n_src >= SP_MOD_SRC) return -1;
            sp_msrc q;
            memset(&q, 0, sizeof q);
            if (kind == 'L') {
                for (int i = 0; i < 4; i++) if (rd(&p, &f[i], i == 3)) return -1;
                q.type = SP_MS_LFO; q.rate = f[0]; q.level = clampf(f[1], -1.0f, 1.0f);
                q.shape = (int)clampf(f[2], 0.0f, 3.0f); q.random = clampf(f[3], 0.0f, 1.0f);
            } else if (kind == 'C') {
                for (int i = 0; i < 2; i++) if (rd(&p, &f[i], 0)) return -1;
                q.type = SP_MS_CURVE; q.rate = f[0]; q.level = clampf(f[1], -1.0f, 1.0f);
                for (int i = 0; i < SP_CURVE_N; i++) {
                    const int x = hexv(p[0]), y = x < 0 ? -1 : hexv(p[1]);
                    if (y < 0) return -1;
                    q.curve[i] = (uint8_t)(16 * x + y);
                    p += 2;
                }
                if (*p && *p != ';') return -1;
            } else if (kind == 'F') {
                for (int i = 0; i < 4; i++) if (rd(&p, &f[i], i == 3)) return -1;
                q.type = SP_MS_FOLLOW; q.rate = clampf(f[0], 0.0f, 32.0f); q.release = clampf(f[1], 0.0f, 32.0f);
                q.level = clampf(f[2], 0.0f, 2.0f); q.shape = f[3] > 0.5f;
            } else {
                if (rd(&p, &f[0], 1)) return -1;
                q.type = SP_MS_MACRO; q.level = clampf(f[0], 0.0f, 1.0f);
            }
            if ((q.type == SP_MS_LFO || q.type == SP_MS_CURVE) && (q.rate == 0.0f || fabsf(q.rate) > 1024.0f)) return -1;
            if (out) out->src[n_src] = q;
            n_src++;
        } else if (kind == 'R') {
            if (n_route >= SP_MOD_ROUTES || rd(&p, &f[0], 0)) return -1;
            const char *e = strchr(p, ',');
            if (!e) return -1;
            int dst = -1;
            const size_t n = (size_t)(e - p);
            for (int i = 0; i < SP_MD_SOURCE && dst < 0; i++) if (strlen(k_md_name[i]) == n && strncmp(p, k_md_name[i], n) == 0) dst = i;
            if (dst < 0 && n == 2 && p[0] == 's' && p[1] >= '0' && p[1] < '0' + SP_MOD_SRC) dst = SP_MD_SOURCE + (p[1] - '0');
            p = e + 1;
            if (dst < 0 || rd(&p, &f[1], 0) || rd(&p, &f[2], 1) || f[0] < 0.0f || f[0] >= (float)SP_MOD_SRC) return -1;
            const int src = (int)f[0];
            if (src + 1 > need) need = src + 1;
            if (dst >= SP_MD_SOURCE && dst - SP_MD_SOURCE + 1 > need) need = dst - SP_MD_SOURCE + 1;
            if (out) out->route[n_route] = (sp_route){ src, dst, f[2] > 0.5f, clampf(f[1], -64.0f, 64.0f) };
            n_route++;
        } else if (kind == 'E') {
            float off, sc;
            if (rd(&p, &off, 0) || rd(&p, &sc, 0)) return -1;
            if (out) { out->eq_on = 1; out->eq_offset = clampf(off, -1.0f, 1.0f); out->eq_scale = clampf(sc, 0.0f, 2.0f); }
            for (int i = 0; i < SP_EQ_BANDS; i++) {
                float v;
                if (rd(&p, &v, i == SP_EQ_BANDS - 1)) return -1;
                if (out) out->eq_raw[i] = clampf(v, -24.0f, 24.0f);
            }
        } else {
            return -1;
        }
        if (*p == ';') p++;
    }
    if (need > n_src) return -1;                              /* a route from (or into) a source that is not there */
    if (out) { out->n_src = n_src; out->n_route = n_route; }
    return 0;
}

int sp_mod_parse(const char *text, sp_mod *out)
{
    if (mod_parse(text, NULL) != 0) return -1;
    return mod_parse(text, out);
}

int sp_mod_format(const sp_mod *m, char *buf, int buf_len)
{
    int o = 0, w;
    if (buf_len <= 0) return -1;
    buf[0] = '\0';
#define SP_PUT(...) do { w = snprintf(buf + o, (size_t)(buf_len - o), __VA_ARGS__); if (w < 0 || w >= buf_len - o) return -1; o += w; } while (0)
    for (int i = 0; i < m->n_src && i < SP_MOD_SRC; i++) {
        const sp_msrc *q = &m->src[i];
        const char *sep = o ? ";" : "";
        if (q->type == SP_MS_LFO) SP_PUT("%sL,%.6g,%.4g,%d,%.4g", sep, (double)q->rate, (double)q->level, q->shape, (double)q->random);
        else if (q->type == SP_MS_FOLLOW) SP_PUT("%sF,%.4g,%.4g,%.4g,%d", sep, (double)q->rate, (double)q->release, (double)q->level, q->shape);
        else if (q->type == SP_MS_MACRO) SP_PUT("%sM,%.4g", sep, (double)q->level);
        else {
            SP_PUT("%sC,%.6g,%.4g,", sep, (double)q->rate, (double)q->level);
            for (int k = 0; k < SP_CURVE_N; k++) SP_PUT("%02x", q->curve[k]);
        }
    }
    for (int i = 0; i < m->n_route && i < SP_MOD_ROUTES; i++) {
        const sp_route *r = &m->route[i];
        char d[4] = { 's', (char)('0' + (r->dst - SP_MD_SOURCE)), 0, 0 };
        SP_PUT("%sR,%d,%s,%.4g,%d", o ? ";" : "", r->src, r->dst < SP_MD_SOURCE ? k_md_name[r->dst] : d, (double)r->amount, r->bipolar);
    }
    if (m->eq_on) {
        SP_PUT("%sE,%.4g,%.4g", o ? ";" : "", (double)m->eq_offset, (double)m->eq_scale);
        for (int i = 0; i < SP_EQ_BANDS; i++) SP_PUT(",%g", (double)(roundf(m->eq_raw[i] * 10.0f) / 10.0f));
    }
#undef SP_PUT
    return o;
}

float sp_weight_gain(float w)
{
    static const float k_w[5] = { 0.0f, 0.442f, 1.0f, 1.30f, 1.585f };   /* at Weight 0, 0.5, 1, 1.5, 2 (measured) */
    const float x = clampf(w, 0.0f, 2.0f) * 2.0f;
    const int i = x >= 4.0f ? 3 : (int)x;
    return k_w[i] + (k_w[i + 1] - k_w[i]) * (x - (float)i);
}

static const float k_up[8] = { 0, 2, 4, 5, 7, 9, 11, 12 }, k_down[8] = { 0, 1, 3, 5, 7, 8, 10, 12 };

float sp_steps_to_st(float x)
{
    const float *k = x < 0.0f ? k_down : k_up;
    const float a = fminf(fabsf(x), 70.0f);
    const int o = (int)(a / 7.0f);
    const float r = a - 7.0f * (float)o;
    const int i = r >= 7.0f ? 6 : (int)r;
    const float st = 12.0f * (float)o + k[i] + (k[i + 1] - k[i]) * (r - (float)i);
    return x < 0.0f ? -st : st;
}

float sp_st_to_steps(float x)
{
    const float *k = x < 0.0f ? k_down : k_up;
    const float a = fminf(fabsf(x), 120.0f);
    const int o = (int)(a / 12.0f);
    const float r = a - 12.0f * (float)o;
    int i = 0;
    while (i < 6 && r >= k[i + 1]) i++;
    const float steps = 7.0f * (float)o + (float)i + (r - k[i]) / (k[i + 1] - k[i]);
    return x < 0.0f ? -steps : steps;
}

static float lfo_wave(int shape, float ph)
{
    switch (shape) {
    case 1: return ph < 0.25f ? 0.5f + 2.0f * ph : ph < 0.75f ? 1.5f - 2.0f * ph : 2.0f * ph - 1.5f;
    case 2: return 1.0f - ph;
    case 3: return ph < 0.5f ? 1.0f : 0.0f;
    default: return 0.5f + 0.5f * sinf(2.0f * SP_PI * ph);
    }
}

static float hash01(uint32_t a)
{
    a ^= a >> 16; a *= 0x7feb352du; a ^= a >> 15; a *= 0x846ca68bu; a ^= a >> 16;
    return (float)(a >> 8) / 16777216.0f;
}

/* every source's value now (advance: a hop has passed, for the free-running ones) */
static void mod_eval(sp_t *s, int advance)
{
    const double beats = s->clock / (double)s->beat_len;
    for (int i = 0; i < s->mod.n_src; i++) {
        const sp_msrc *q = &s->mod.src[i];
        float v = 0.0f;
        if (q->type == SP_MS_LFO || q->type == SP_MS_CURVE) {
            double cyc;
            if (q->rate > 0.0f) {
                cyc = beats / (double)q->rate;
            } else {
                if (advance) s->ms_cyc[i] += (double)(-q->rate) * SP_HOP / (double)s->sr;
                cyc = s->ms_cyc[i];
            }
            const float ph = (float)(cyc - floor(cyc));
            if (q->type == SP_MS_LFO) {
                v = lfo_wave(q->shape, ph);
                if (q->random > 0.0f) {                       /* a smooth wander: a new random point every quarter cycle */
                    const double r = cyc * 4.0;
                    const double seg = floor(r);
                    const float t = 0.5f - 0.5f * cosf(SP_PI * (float)(r - seg));
                    const uint32_t k = (uint32_t)(int64_t)seg * 2654435761u + 977u * (uint32_t)i;
                    const float a = hash01(k), b = hash01(k + 2654435761u);
                    v += q->random * (a + (b - a) * t - v);
                }
            } else {
                const float x = ph * (float)SP_CURVE_N;
                const int k = (int)x;
                const float c0 = q->curve[k % SP_CURVE_N], c1 = q->curve[(k + 1) % SP_CURVE_N];
                v = (c0 + (c1 - c0) * (x - (float)k)) / 255.0f;
            }
            v = q->level >= 0.0f ? q->level * v : -q->level * (1.0f - v);
        } else if (q->type == SP_MS_FOLLOW) {
            v = clampf(q->level * 0.70f * powf(s->fol_env[i], 0.54f), 0.0f, 1.0f);
            if (q->shape) v = 1.0f - v;
        } else if (q->type == SP_MS_MACRO) {
            v = q->level;
        }
        s->ms_val[i] = v;
    }
    for (int i = 0; i < s->mod.n_route; i++) {                 /* the macros: their own value plus what drives them */
        const sp_route *r = &s->mod.route[i];
        const int t = r->dst - SP_MD_SOURCE;
        if (t < 0 || s->mod.src[t].type != SP_MS_MACRO || s->mod.src[r->src].type == SP_MS_MACRO) continue;
        const float v = s->ms_val[r->src];
        s->ms_val[t] += r->amount * (r->bipolar ? 2.0f * v - 1.0f : v);
    }
    for (int i = 0; i < s->mod.n_src; i++) if (s->mod.src[i].type == SP_MS_MACRO) s->ms_val[i] = clampf(s->ms_val[i], 0.0f, 1.0f);
}

static void apply(sp_t *s, const sp_params *p);

/* the controls as set plus the routes, applied */
static void mod_apply(sp_t *s)
{
    sp_params q = s->base;
    float eqo = s->mod.eq_offset, eqs = s->mod.eq_scale;
    /* Pitch and the voices' intervals move in steps of a major scale (as the reference's do) */
    float psteps = sp_st_to_steps(q.pitch), isteps[SP_VOICES];
    int pmov = 0, imov[SP_VOICES] = { 0 }, omov[SP_VOICES] = { 0 };
    for (int k = 0; k < SP_VOICES; k++) isteps[k] = sp_st_to_steps(q.pv[k].interval);
    for (int i = 0; i < s->mod.n_route; i++) {
        const sp_route *r = &s->mod.route[i];
        if (r->dst >= SP_MD_SOURCE) continue;
        const float v = s->ms_val[r->src];
        const float d = r->amount * (r->bipolar ? 2.0f * v - 1.0f : v);
        switch (r->dst) {
        case SP_MD_SHAPE: q.shape += d; break;
        case SP_MD_COLOR: q.color += d; break;
        case SP_MD_FORMANT: q.formant += d; break;
        case SP_MD_RES: q.resolution += d; break;
        case SP_MD_TILT: q.tilt += d; break;
        case SP_MD_WIDTH: q.width += d; break;
        case SP_MD_BLUR: q.blur += d; break;
        case SP_MD_BREATH: q.breath += d; break;
        case SP_MD_MIX: q.mix += d; break;
        case SP_MD_DETUNE: q.detune += d; break;
        case SP_MD_PITCH: psteps += d; pmov = 1; break;
        case SP_MD_EQ_OFFSET: eqo += d; break;
        case SP_MD_EQ_SCALE: eqs += d; break;
        default: {
            const int k = (r->dst - SP_MD_V_LEVEL) % SP_VOICES, what = (r->dst - SP_MD_V_LEVEL) / SP_VOICES;
            if (what == 0) q.pv[k].level += d;
            else if (what == 1) q.pv[k].pan += d;
            else if (what == 2) { q.pv[k].octave += d; omov[k] = 1; }
            else { isteps[k] += d; imov[k] = 1; }
        }
        }
    }
    /* Moved, they go in whole steps (the reference, measured 2026-12-08: Pitch +0.4 steps plays the note unmoved, +0.6
     * and +1 the next step up, on a voice and a fixed one alike; so does a voice's Interval). Celestial Shimmer's random
     * LFO wanders Pitch by 0..0.4 steps: the reference's drone stays on its note, ours had wandered up to 80 cents sharp
     * and smeared the harmonics. A voice's Octave moves in whole octaves (-0.75 plays -1, -0.5 plays 0): the same
     * preset sweeps one voice over four octaves, which ours had glided through, off the scale, against its drones.
     * Halves go up, as the octave's do. */
    if (pmov) q.pitch = sp_steps_to_st(floorf(psteps + 0.5f));
    for (int k = 0; k < SP_VOICES; k++) {
        if (imov[k]) q.pv[k].interval = sp_steps_to_st(floorf(isteps[k] + 0.5f));
        if (omov[k]) q.pv[k].octave = floorf(q.pv[k].octave + 0.5f);
    }
    q.shape = clampf(q.shape, 0.0f, 1.0f); q.color = clampf(q.color, 0.0f, 1.0f);
    q.formant = clampf(q.formant, -24.0f, 24.0f); q.resolution = clampf(q.resolution, 0.0f, 1.0f);
    q.tilt = clampf(q.tilt, -1.0f, 1.0f); q.width = clampf(q.width, 0.0f, 1.0f); q.blur = clampf(q.blur, 0.0f, 1.0f);
    q.breath = clampf(q.breath, 0.0f, 1.0f); q.mix = clampf(q.mix, 0.0f, 1.0f); q.detune = clampf(q.detune, 0.0f, 1.0f);
    q.pitch = clampf(q.pitch, -24.0f, 24.0f);
    for (int k = 0; k < SP_VOICES; k++) {
        q.pv[k].level = clampf(q.pv[k].level, 0.0f, 2.0f); q.pv[k].pan = clampf(q.pv[k].pan, -1.0f, 1.0f);
        q.pv[k].octave = clampf(q.pv[k].octave, -2.0f, 2.0f); q.pv[k].interval = clampf(q.pv[k].interval, -24.0f, 24.0f);
    }
    if (s->mod.eq_on) {                                        /* the moving EQ: shifted, scaled, added to sp_eq */
        eqo = clampf(eqo, -1.0f, 1.0f); eqs = clampf(eqs, 0.0f, 2.0f);
        for (int i = 0; i < SP_EQ_BANDS; i++) {
            const float x = clampf((float)i - 15.0f * eqo, 0.0f, (float)(SP_EQ_BANDS - 1));
            const int j = x >= (float)(SP_EQ_BANDS - 2) ? SP_EQ_BANDS - 2 : (int)x;
            const float v = s->mod.eq_raw[j] + (s->mod.eq_raw[j + 1] - s->mod.eq_raw[j]) * (x - (float)j);
            q.eq_db[i] = clampf(q.eq_db[i] + clampf(v * eqs, -24.0f, 24.0f), -24.0f, 24.0f);
        }
    }
    apply(s, &q);
}

void sp_set_mod(sp_t *s, const sp_mod *m)
{
    if (memcmp(&s->mod, m, sizeof *m) == 0) return;
    s->mod = *m;
    s->mod_on = m->n_route > 0 || m->eq_on;
    for (int i = 0; i < SP_MOD_SRC; i++) {
        const sp_msrc *q = &m->src[i];
        s->fol_ka[i] = q->type == SP_MS_FOLLOW && q->rate > 0.0f ? 1.0f - expf(-1.0f / (q->rate * s->sr)) : 1.0f;
        s->fol_kr[i] = q->type == SP_MS_FOLLOW && q->release > 0.0f ? 1.0f - expf(-1.0f / (q->release * s->sr)) : 1.0f;
    }
    mod_eval(s, 0);
    if (s->mod_on) mod_apply(s);
    else apply(s, &s->base);
}

/* Where the reference's EQ bands sit (Hz, measured with +24 dB boosts); the gain between two is linear in log f. */
static const float k_eq_hz[SP_EQ_BANDS] = {
    55, 85, 110, 165, 230, 310, 400, 505, 620, 760, 920, 1110, 1320, 1560, 1850,
    2180, 2580, 3040, 3580, 4230, 5000, 5850, 6850, 8000, 9350, 10900, 12600, 14500, 16600, 18700 };

/* The setting's gain (dB) at f: linear in log f between band centres; below -12 it falls steeply (measured: a run of
 * bands at -12 reads -12, at -24 about -60, a kill) */
static float eq_gain_db(const float *db, float f)
{
    int i = 0;
    while (i < SP_EQ_BANDS - 2 && f > k_eq_hz[i + 1]) i++;
    const float t = f <= k_eq_hz[i] ? 0.0f : f >= k_eq_hz[i + 1] ? 1.0f : log2f(f / k_eq_hz[i]) / log2f(k_eq_hz[i + 1] / k_eq_hz[i]);
    const float g = db[i] + (db[i + 1] - db[i]) * t;
    return g < -12.0f ? -12.0f + SP_EQ_KNEE * (g + 12.0f) : g;
}

/* How far the EQ is smoothed (Hz, about a Gaussian in power) at a Resolution: the reference fits its envelope to the
 * EQ'd voice, so its fit's resolution smooths the EQ too, by the same width at every frequency (measured, the lab's
 * eqh sweep: 66 Hz at 100 %, 300 Hz at 50 %, 2.2 kHz at 0; within ~0.5 dB rms over single bands and runs of five) */
static float eq_sigma(float res)
{
    static const float k_r[] = { 0.0f, 0.1f, 0.25f, 0.4f, 0.5f, 0.75f, 1.0f };
    static const float k_s[] = { SP_EQ_SIG };
    res = clampf(res, 0.0f, 1.0f);
    int i = 0;
    while (i < 5 && res > k_r[i + 1]) i++;
    return k_s[i] + (k_s[i + 1] - k_s[i]) * (res - k_r[i]) / (k_r[i + 1] - k_r[i]);
}

/* A running mean of odd width w over v (n points, the ends held), in place; tmp is scratch. */
static void box(float *v, float *tmp, int n, int w)
{
    const int h = w / 2;
    float acc = 0.0f;
    for (int j = -h; j <= h; j++) acc += v[j < 0 ? 0 : j >= n ? n - 1 : j];
    for (int i = 0; i < n; i++) {
        tmp[i] = acc / (float)w;
        const int out = i - h, in = i + h + 1;
        acc += v[in >= n ? n - 1 : in] - v[out < 0 ? 0 : out];
    }
    memcpy(v, tmp, sizeof(float) * (size_t)n);
}

/* The EQ, for the current Character and Resolution. A tonal carrier takes it on its harmonics, after the fit, so a
 * cut is as deep as set whatever the all-pole fit could hold (smoothed as the reference's coarse fits smooth it); a
 * texture has no harmonics to take it, and Oracle's tone is mostly noise added after its table, so for those the voice
 * is EQ'd before the fit. */
static void set_eq(sp_t *s)
{
    const float *db = s->p.eq_db;
    const int tex = spo_is_texture(s->p.character) || s->p.character == SP_ORACLE;
    const float res = tex ? 1.0f : clampf(s->p.resolution, 0.0f, 1.0f);
    if (memcmp(s->eq_db, db, sizeof s->eq_db) == 0 && tex == s->eq_tex && res == s->eq_res) return;
    memcpy(s->eq_db, db, sizeof s->eq_db);
    s->eq_tex = tex;
    s->eq_res = res;
    s->eq_on = 0;
    for (int i = 0; i < SP_EQ_BANDS; i++) if (db[i] != 0.0f) s->eq_on = 1;
    s->eq_pre = s->eq_on && tex;
    s->osc.eq = s->eq_on && !tex ? s->eq_car : NULL;
    if (!s->eq_on) return;
    if (tex) {
        for (int b = 0; b < SP_NB; b++) s->eq_pw[b] = powf(10.0f, eq_gain_db(db, (float)b * s->sr / (float)SP_N) / 10.0f);
        return;
    }
    float tmp[SP_NB];
    const float bin_hz = s->sr / (float)SP_N;
    for (int b = 0; b < SP_NB; b++) s->eq_pw[b] = powf(10.0f, eq_gain_db(db, (b > 0 ? (float)b : 0.5f) * bin_hz) / 10.0f);
    const float sg = eq_sigma(res) / bin_hz;                     /* in bins */
    if (sg > 0.3f) {                                             /* three running means ~ a Gaussian: var = (w^2 - 1) / 4 */
        int w = (int)lroundf(sqrtf(4.0f * sg * sg + 1.0f));
        if (!(w & 1)) w++;
        for (int k = 0; k < 3; k++) box(s->eq_pw, tmp, SP_NB, w);
    }
    for (int b = 0; b < SP_NB; b++) {                            /* (the running sums can dip a hair under 0 beside a kill) */
        if (!(s->eq_pw[b] > 1e-12f)) s->eq_pw[b] = 1e-12f;
        s->eq_car[b] = sqrtf(s->eq_pw[b]);
    }
    s->osc.eq_hz = bin_hz;
    s->osc.eq_n = SP_NB;
    for (int b = 0; b <= SP_HOP; b++) {                          /* the breath's bins (SP_N / (2 SP_HOP) of ours each) */
        const float x = clampf((float)b * (float)SP_N / (float)(2 * SP_HOP), 0.0f, (float)(SP_NB - 1) - 1e-3f);
        const int i = (int)x;
        s->br_g[b] = s->eq_car[i] + (s->eq_car[i + 1] - s->eq_car[i]) * (x - (float)i);
    }
}

/* The next hop of EQ'd breath noise into br_out (unit RMS before the EQ). */
static void breath_hop(sp_t *s)
{
    const int n = 2 * SP_HOP;
    const float norm = 1.0f / sqrtf((float)(n - 2) * (2.0f / 3.0f));   /* E|X|^2 = 2/3 a bin, n - 2 bins */
    float *re = s->re, *im = s->im;
    re[0] = im[0] = re[SP_HOP] = im[SP_HOP] = 0.0f;
    for (int b = 1; b < SP_HOP; b++) {                  /* two noises at once: Z = A + iB, each with its mirror image */
        const float g = s->br_g[b] * norm;
        const float ar = g * frand(&s->rng), ai = g * frand(&s->rng), br = g * frand(&s->rng), bi = g * frand(&s->rng);
        re[b] = ar - bi;     im[b] = ai + br;
        re[n - b] = ar + bi; im[n - b] = br - ai;
    }
    fft_run(&s->fft, re, im, n, 1);
    for (int i = 0; i < SP_HOP; i++) {
        s->br_out[i] = s->br_ola[i] + re[i] * s->br_win[i];
        s->br_ola[i] = re[i + SP_HOP] * s->br_win[i + SP_HOP];
        s->br_out2[i] = s->br_ola2[i] + im[i] * s->br_win[i];
        s->br_ola2[i] = im[i + SP_HOP] * s->br_win[i + SP_HOP];
    }
}

/* The all-pole order at a Resolution (0..1), fractional: measured against the reference's (the lab's ev_fit_res.py,
 * three vowels at two output pitches): 25 % ~ order 3, 50 % ~ 28, 75 % ~ 72 (within 0.4 dB), 100 % past 80; 0 % is
 * flatter than order 1 (a gentle tilt). Piecewise linear between those. */
static float order_of(float res)
{
    static const float k_res[] = { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    static const float k_ord[] = { 0.5f, 3.0f, 28.0f, 72.0f, 90.0f };
    res = clampf(res, 0.0f, 1.0f);
    int i = 0;
    while (i < 3 && res > k_res[i + 1]) i++;
    return k_ord[i] + (k_ord[i + 1] - k_ord[i]) * (res - k_res[i]) / (k_res[i + 1] - k_res[i]);
}

static void set_order(sp_t *s)
{
    const float o = s->order_force > 0 ? (float)s->order_force : s->order_force < 0 ? 0.0f : order_of(s->p.resolution);
    s->order = (int)ceilf(o);
    if (s->order > SP_ORDER_MAX) s->order = SP_ORDER_MAX;
    s->order_frac = s->order > 0 ? o - (float)(s->order - 1) : 0.0f;
}

void sp_init(sp_t *s, float sr)
{
    memset(s, 0, sizeof *s);
    s->sr = sr;
    fft_init(&s->fft, SP_N);
    float wsum = 0.0f;
    for (int i = 0; i < SP_N; i++) { s->win[i] = 0.5f - 0.5f * cosf(2.0f * SP_PI * ((float)i + 0.5f) / (float)SP_N); wsum += s->win[i] * s->win[i]; }
    for (int i = 0; i < SP_N; i++) s->win[i] /= sqrtf(wsum / (float)SP_N);   /* unit power gain: r[0] = the segment's mean square */
    s->hop_left = SP_HOP;
    s->rng = 0x9e3779b9u;
    spo_init(&s->osc, sr);
    s->al_g = 1.0f;
    s->k_al_p  = 1.0f - expf(-1.0f / (0.020f * sr));      /* Auto Level, as Resynth's: short-term power */
    s->k_al_ms = 1.0f - expf(-1.0f / (0.250f * sr));      /* the level reference: a slow RMS (250 ms) */
    s->k_rel = powf(10.0f, -0.1f * SP_RELEASE_DB_S * (float)SP_HOP / sr);
    s->rel_w = 1.0f;
    {
        const float lw = 2.0f * SP_PI * 60.0f / sr;      /* Gaussian lag window, 60 Hz: no peak narrower than that */
        for (int i = 0; i <= SP_ORDER_MAX; i++) { const float x = lw * (float)i; s->lagw[i] = expf(-0.5f * x * x); }
        const float bin_hz = sr / (float)SP_N;
        for (int i = 0; i < 16; i++) {                   /* the screen's bars: log-spaced bands 100 Hz .. 12 kHz */
            const float f0 = 100.0f * powf(120.0f, (float)i / 16.0f), f1 = 100.0f * powf(120.0f, (float)(i + 1) / 16.0f);
            int b0 = (int)(f0 / bin_hz), b1 = (int)(f1 / bin_hz);
            if (b1 <= b0) b1 = b0 + 1;
            if (b1 > SP_NB) b1 = SP_NB;
            s->bar_b0[i] = (short)b0; s->bar_b1[i] = (short)b1;
        }
        s->tilt_at = -2.0f;
    }
    s->hf_a = 1.0f / (1.0f + 2.0f * SP_PI * 2000.0f / sr);
    s->k_hf = 1.0f - expf(-1.0f / (0.005f * sr));
    s->k_al_g  = 1.0f - expf(-1.0f / (0.150f * sr));
    s->k_al_dn = 1.0f - expf(-1.0f / (0.040f * sr));
    s->al_block = (int)(0.010f * sr);                     /* the typical peak: of 10 ms blocks, up in ~50 ms, down in 2 s */
    s->al_left = s->al_block;
    s->k_pk_a = 1.0f - expf(-0.010f / 0.050f);
    s->k_pk_r = 1.0f - expf(-0.010f / 2.0f);
    for (int i = 0; i < SP_VOICES; i++) spo_voice_init(&s->v[i].osc, 0x12345u + 7919u * (uint32_t)i);
    s->k_amp = 1.0f - expf(-1.0f / (0.010f * sr));
    s->k_pitch = 1.0f - expf(-1.0f / (0.012f * sr));
    s->beat_len = 0.5f * sr;
    s->last_div = -1;
    s->g_now = s->g_goal = 0.0f;
    s->vol = s->vol_goal = 1.0f;
    s->makeup = s->makeup_goal = 1.0f;
    s->mix_now = 1.0f;
    s->dry_lat = SP_N / 2;
    s->eq_res = -1.0f;
    for (int i = 0; i < 2 * SP_HOP; i++) s->br_win[i] = sinf(SP_PI * ((float)i + 0.5f) / (float)(2 * SP_HOP));   /* sqrt-Hann */
    sp_params p = { 0 };
    p.character = SP_UNISON; p.shape = 0.0f; p.color = 0.5f; p.resolution = 1.0f; p.mix = 1.0f;
    p.retune = 1.0f; p.speed_ms = 25.0f; p.width = 0.5f; p.breath = 1.0f;
    sp_set(s, &p);
}

void sp_set(sp_t *s, const sp_params *p)
{
    s->base = *p;
    if (s->mod_on) mod_apply(s);           /* (the sources as of the last hop) */
    else apply(s, p);
}

static void apply(sp_t *s, const sp_params *p)
{
    const int was_freeze = s->p.freeze;
    s->p = *p;
    s->p.character = p->character < 0 ? 0 : p->character >= SP_NCHAR ? SP_NCHAR - 1 : p->character;
    set_order(s);
    set_eq(s);
    /* Speed: the correction's time constant (ms); 0 = at once */
    s->corr_a = p->speed_ms <= 0.0f ? 1.0f : 1.0f - expf(-1.0f / (0.001f * p->speed_ms * s->sr));
    s->vol_goal = powf(10.0f, p->volume_db / 20.0f);
    spo_set(&s->osc, s->p.character, p->shape, p->color, p->detune, p->width);
    if (p->freeze != was_freeze) {
        s->frozen = 0;                       /* a new freeze setting takes a fresh snapshot (below, at the next hop) */
        s->hold_hops = 0;
        s->last_div = -1;
    }
    /* textures come in bursts: level them over a longer time, so the gaps are not filled */
    s->k_lv = 1.0f - expf(-1.0f / ((spo_is_texture(s->p.character) ? 0.6f : 0.15f) * s->sr));
    float st[SP_VOICES];
    const int custom = p->harmony == SP_HARM_PRESET && p->n_pv > 0;
    const int n = custom ? p->n_pv : p->harmony == SP_HARM_PADS ? s->n_pads : sp_harmony_offsets(p->harmony, st);
    for (int i = 0; i < SP_VOICES; i++) {
        sp_voice *v = &s->v[i];
        v->amp_goal = i >= n ? 0.0f : custom ? sp_weight_gain(p->pv[i].level) : 1.0f;
        v->on_goal = i < n ? 1.0f : 0.0f;
        if (i < n && custom) {
            v->st = roundf(p->pv[i].interval); v->octave = 12.0f * roundf(p->pv[i].octave); v->fixed = p->pv[i].fixed;
        } else if (i < n && p->harmony != SP_HARM_PADS) {
            v->st = st[i]; v->octave = 0.0f; v->fixed = 0;
        }
        /* the voices spread evenly across the field, the first in the middle; a preset's have their own places */
        float pan = n <= 1 ? 0.0f : (i == 0 ? 0.0f : ((i & 1) ? -1.0f : 1.0f) * (0.35f + 0.3f * (float)((i - 1) / 2)));
        if (custom) pan = i < n ? p->pv[i].pan : 0.0f;
        const float a = (pan + 1.0f) * 0.25f * SP_PI;
        v->pl = cosf(a) * 1.41421356f; v->pr = sinf(a) * 1.41421356f;
    }
}

void sp_set_bpm(sp_t *s, float bpm)
{
    if (bpm < 20.0f) bpm = 20.0f;
    if (bpm > 400.0f) bpm = 400.0f;
    s->beat_len = 60.0f / bpm * s->sr;
}

void sp_set_beat(sp_t *s, double beat)
{
    if (beat >= 0.0) s->clock = beat * (double)s->beat_len;
}

void sp_set_pads(sp_t *s, const int *notes, int n)
{
    if (n > SP_VOICES) n = SP_VOICES;
    s->n_pads = n;
    for (int i = 0; i < n; i++) s->pads[i] = notes[i];
    if (s->p.harmony == SP_HARM_PADS) sp_set(s, &s->p);
}

int sp_latency(const sp_t *s) { return s->dry_lat; }

void sp_set_autolevel(sp_t *s, int on) { s->autolevel = on != 0; }

void sp_force_order(sp_t *s, int order)
{
    s->order_force = order < 0 ? 0 : order > SP_ORDER_MAX ? SP_ORDER_MAX : order == 0 ? -1 : order;
    set_order(s);
}

int sp_voices(const sp_t *s)
{
    int n = 0;
    for (int i = 0; i < SP_VOICES; i++) n += s->v[i].amp_goal > 0.0f;
    return n;
}

/* ---- the envelope ---------------------------------------------------------------------------------------------- */

/* Levinson-Durbin on r[0..p]: reflection coefficients k[0..p-1] (|k| < 1) and the prediction error. */
static float levinson(const float *r, int p, float *k)
{
    float a[SP_ORDER_MAX + 1];
    float e = r[0];
    a[0] = 1.0f;
    for (int i = 1; i <= p; i++) a[i] = 0.0f;
    for (int i = 1; i <= p; i++) {
        float acc = r[i];
        for (int j = 1; j < i; j++) acc += a[j] * r[i - j];
        float ki = e > 0.0f ? -acc / e : 0.0f;
        ki = clampf(ki, -0.9995f, 0.9995f);
        k[i - 1] = ki;
        for (int j = 1, l = i - 1; j <= l; j++, l--) {      /* a[j] += ki a[i - j], in pairs: no copy */
            const float aj = a[j], al = a[l];
            a[j] = aj + ki * al;
            if (j != l) a[l] = al + ki * aj;
        }
        a[i] = ki;
        e *= 1.0f - ki * ki;
    }
    return e;
}

static void analyse(sp_t *s)
{
    /* the window, oldest sample first: a real frame through a half-size complex FFT, the even samples as the real
     * part and the odd ones as the imaginary, unpacked: X[k] = E[k] + e^(-2 pi i k / N) O[k] */
    const int NH = SP_N / 2;
    float *zr = s->re, *zi = s->im;
    for (int m = 0; m < NH; m++) {
        const int i = 2 * m;
        zr[m] = s->ring[(s->wpos + i) & (SP_N - 1)] * s->win[i];
        zi[m] = s->ring[(s->wpos + i + 1) & (SP_N - 1)] * s->win[i + 1];
    }
    fft_run(&s->fft, zr, zi, NH, 0);
    float pw[SP_NB];
    const float norm = 1.0f / (float)SP_N;               /* |X|^2 / N */
    for (int k = 0; k < NH; k++) {
        const int m = (NH - k) & (NH - 1);
        const float ar = zr[k], ai = zi[k], br = zr[m], bi = -zi[m];        /* Z[k], conj Z[NH - k] */
        const float er = 0.5f * (ar + br), ei = 0.5f * (ai + bi);
        const float or_ = 0.5f * (ai - bi), oi = -0.5f * (ar - br);
        const float wr = s->fft.cs[k], wi = -s->fft.sn[k];
        const float xr = er + (wr * or_ - wi * oi), xi = ei + (wr * oi + wi * or_);
        pw[k] = (xr * xr + xi * xi) * norm;
    }
    pw[NH] = (zr[0] - zi[0]) * (zr[0] - zi[0]) * norm;  /* Nyquist: E[0] - O[0] */
    {   /* how hissy: the share of energy above 2 kHz. Sung notes measured under 1 %, consonants mostly over 60 % */
        const int lo = (int)(80.0f * (float)SP_N / s->sr) + 1, hi = (int)(2000.0f * (float)SP_N / s->sr);
        float all = 0.0f, top = 0.0f;
        for (int b = lo; b < SP_NB; b++) { all += pw[b]; if (b >= hi) top += pw[b]; }
        s->hiss = all > 1e-12f ? clampf((top / all - 0.03f) / 0.17f, 0.0f, 1.0f) : 0.0f;
    }
    /* Formant: the envelope read at f / ratio (linear interpolation in power) */
    const float ratio = powf(2.0f, s->p.formant / 12.0f);
    const float tilt_db_oct = 6.0f * s->p.tilt;       /* Sculpt: +-6 dB per octave about 1 kHz */
    if (tilt_db_oct != 0.0f && s->p.tilt != s->tilt_at) {
        const float bin_hz = s->sr / (float)SP_N;
        s->tilt_pw[0] = 1.0f;
        for (int b = 1; b < SP_NB; b++) s->tilt_pw[b] = powf(10.0f, tilt_db_oct * log2f((float)b * bin_hz / 1000.0f) / 10.0f);
        s->tilt_at = s->p.tilt;
    }
    for (int b = 0; b < SP_NB; b++) {
        const float src = (float)b / ratio;
        const int i0 = (int)src;
        const float fr = src - (float)i0;
        float v = i0 + 1 < SP_NB ? pw[i0] + (pw[i0 + 1] - pw[i0]) * fr : 0.0f;
        if (tilt_db_oct != 0.0f) v *= s->tilt_pw[b];
        if (s->eq_pre) v *= s->eq_pw[b];
        s->pow_now[b] = v + 1e-14f;
    }
    /* Freeze / Blur: what the filter is fitted to */
    const int fz = s->p.freeze;
    int take = 1;
    if (fz == SP_FREEZE_HOLD) {
        take = !s->frozen;
    } else if (fz >= SP_FREEZE_4) {
        /* a new snapshot in each new division of the beat grid, 1/16 .. a bar of 4/4 (the reference: on the grid from the
         * transport's start) */
        const float div = fz == SP_FREEZE_4 ? 1.0f : fz == SP_FREEZE_8 ? 0.5f : fz == SP_FREEZE_2 ? 2.0f : fz == SP_FREEZE_1 ? 4.0f : 0.25f;
        const long d = (long)floor(s->clock / (double)(div * s->beat_len));
        take = d != s->last_div;
        s->last_div = d;
    }
    if (fz != SP_FREEZE_OFF) {
        if (take) {
            memcpy(s->pow_env, s->pow_now, sizeof s->pow_env); s->have_env = 1; s->held_midi = s->midi_in + s->corr;
            if (fz == SP_FREEZE_HOLD) {
                /* Hold waits for a steady voice (a preset picked in silence would otherwise hold silence): until then
                 * it follows the voice as if off */
                s->hold_hops = s->voiced ? s->hold_hops + 1 : 0;
                s->frozen = s->hold_hops >= SP_HOLD_HOPS;
            } else {
                s->frozen = 1;
            }
        }
    } else {
        /* Blur: a one-pole over hops with the reference's time constant, tau = 55 ms (b / (1 - b))^1.1 (measured:
         * ~60 ms at 50 %, 165 ms at 75 %, 685 ms at 90 %; 100 % holds) */
        const float b = clampf(s->p.blur, 0.0f, 1.0f);
        float a = 1.0f;
        if (b >= 0.999f) a = s->have_env ? 0.0f : 1.0f;
        else if (b > 0.0f && s->have_env) a = 1.0f - expf(-(float)SP_HOP / (0.055f * powf(b / (1.0f - b), 1.1f) * s->sr));
        float p_was = 0.0f, p_new = 0.0f;
        for (int i = 0; i < SP_NB; i++) {
            s->pow_was[i] = s->pow_env[i];
            p_was += s->pow_env[i];
            s->pow_env[i] += a * (s->pow_now[i] - s->pow_env[i]);
            p_new += s->pow_env[i];
        }
        /* Release: the voice's level falls no faster than SP_RELEASE_DB_S. A mic with its own noise gate cut the ends of
         * sung notes to digital silence in under 50 ms (a capture on the Move, 2026-12-08: 13 times in 81 s), and the
         * carriers stopped dead with it. Falling faster than that, the envelope keeps the shape it had in the part the
         * fall overran (silence has no vowel to follow) and fades at the release rate. */
        const float floor_p = s->k_rel * p_was;
        s->rel_w = 1.0f;
        if (s->have_env && p_new < floor_p && p_was > 1e-12f) {
            const float w = p_new / floor_p;                 /* 0: all of the fall overran; 1: none of it */
            s->rel_w = w;
            const float gn = p_new > 0.0f ? floor_p * w / p_new : 0.0f, go = floor_p * (1.0f - w) / p_was;
            for (int i = 0; i < SP_NB; i++) s->pow_env[i] = gn * s->pow_env[i] + go * s->pow_was[i];
            s->hiss *= w;            /* what is left under a gated mic is a bit or two of white noise, not a consonant */
        }
        s->have_env = 1;
    }
    /* back to an autocorrelation: the inverse FFT of the (real, even) power spectrum, as a half-size one whose real
     * part is the even lags and imaginary the odd: Z[k] = (X[k] + X[k + N/2]) + i (X[k] - X[k + N/2]) e^(2 pi i k / N) */
    {
        const float *P = s->pow_env;
        for (int k = 0; k < NH; k++) {
            const float A = P[k] + P[NH - k], D = P[k] - P[NH - k];
            s->re[k] = A - D * s->fft.sn[k];
            s->im[k] = D * s->fft.cs[k];
        }
        fft_run(&s->fft, s->re, s->im, NH, 1);
    }
    s->env_ms = s->re[0] / (float)SP_N;
    if (s->osc.eq) {                                   /* the EQ comes after the fit: the level is of the EQ'd voice */
        float a = s->pow_env[0] * s->eq_pw[0] + s->pow_env[SP_NB - 1] * s->eq_pw[SP_NB - 1];
        for (int b = 1; b < SP_NB - 1; b++) a += 2.0f * s->pow_env[b] * s->eq_pw[b];
        s->env_ms = a / (float)SP_N;
    }
    if (s->out_ms > 1e-10f && s->ref_ms > 0.0f) s->makeup_goal = clampf(sqrtf(s->ref_ms / s->out_ms), 0.125f, 16.0f);
    float r[SP_ORDER_MAX + 1];
    const int p = s->order;
    for (int i = 0; i <= p; i++) r[i] = ((i & 1) ? s->im[i >> 1] : s->re[i >> 1]) / (float)SP_N * s->lagw[i];
    r[0] *= 1.0001f;                                   /* white-noise correction */
    float k[SP_ORDER_MAX];
    float e = levinson(r, p, k);
    if (p > 0) {                                       /* the fractional order: the last coefficient in part */
        k[p - 1] *= s->order_frac;
        e = r[0];
        for (int i = 0; i < p; i++) e *= 1.0f - k[i] * k[i];
    }
    for (int i = 0; i < SP_ORDER_MAX; i++) {
        s->k_goal[i] = i < p ? k[i] : 0.0f;
        s->k_step[i] = (s->k_goal[i] - s->k_now[i]) / (float)SP_HOP;
    }
    s->g_goal = sqrtf(e > 0.0f ? e : 0.0f);
    s->g_step = (s->g_goal - s->g_now) / (float)SP_HOP;
    /* the screen's 16 bars: log-spaced bands 100 Hz .. 12 kHz, dB over 60 dB */
    for (int i = 0; i < 16; i++) {
        const int b0 = s->bar_b0[i], b1 = s->bar_b1[i];
        float acc = 0.0f;
        for (int b = b0; b < b1; b++) acc += s->pow_env[b] * (s->osc.eq ? s->eq_pw[b] : 1.0f);
        const float db = 10.0f * log10f(acc / (float)(b1 - b0) + 1e-14f);
        s->bars[i] = clampf((db + 100.0f) / 60.0f, 0.0f, 1.0f);
    }
}

/* All-pole lattice, reflection coefficients k[0..p-1] (A(z) from levinson), one sample. */
static float lattice(float *g, const float *k, int p, float x)
{
    float f = x;
    for (int m = p - 1; m >= 0; m--) {
        f -= k[m] * g[m];
        g[m + 1] = g[m] + k[m] * f;
    }
    g[0] = f;
    return f;
}

/* A note moved to the nearest of the scale (ties down). */
static float snap(const sp_t *s, float note) { return (float)cher_quantize(note, s->p.root, s->p.scale, -1); }

/* A voice's pitch (MIDI) over the retuned pitch `base`. An interval (and Pitch with it: the reference's Interval Shift)
 * is applied in the scale: snap, add, snap again; what Retune left of the sung pitch's own deviation stays. Pitch moves
 * a fixed voice in the scale too (measured: G3 fixed, +1 step in C minor plays Ab3). */
static float voice_note(const sp_t *s, const sp_voice *v, float base)
{
    const int scaled = s->p.scale != SP_SCALE_CHROMATIC;
    const float st = v->st + s->p.pitch;
    if (v->fixed) return (scaled ? snap(s, 60.0f + st) : 60.0f + st) + v->octave;
    if (s->p.harmony != SP_HARM_PRESET || !scaled || st == 0.0f) return base + st + v->octave;
    const float b = snap(s, base);
    return snap(s, b + st) + (base - b) + v->octave;
}

/* ---- per sample ------------------------------------------------------------------------------------------------ */

void sp_tracker_ran(sp_t *s) { s->trk_ago = 0; }

void sp_tick(sp_t *s, float in, float t0, float *out_l, float *out_r)
{
    if (s->trk_ago < 1 << 20) s->trk_ago++;
    s->ring[s->wpos] = in;
    s->wpos = (s->wpos + 1) & (SP_N - 1);
    s->dry[s->dpos] = in;
    const float dry = s->dry[(s->dpos - s->dry_lat) & (SP_N - 1)];
    s->dpos = (s->dpos + 1) & (SP_N - 1);
    s->clock += 1.0;
    /* The hiss now (5 ms), on the input as the envelope sees it (the dry path's delay is the window's centre). The
     * hop's hiss reads a 23 ms window: on a real voice (2026-12-08) it stayed high 10-30 ms into the vowel after each
     * s or t, and Breath's noise covered the vowel's start. Sung vowels measure under 0.02, s / sh / t over 0.19. */
    {
        const float h1 = s->hf_a * (s->hf_y1 + dry - s->hf_x1);
        s->hf_x1 = dry;
        s->hf_y1 = fabsf(h1) < 1e-15f ? 0.0f : h1;
        const float h2 = s->hf_a * (s->hf_y2 + s->hf_y1 - s->hf_x2);
        s->hf_x2 = s->hf_y1;
        s->hf_y2 = fabsf(h2) < 1e-15f ? 0.0f : h2;
        s->hf_ph += s->k_hf * (s->hf_y2 * s->hf_y2 - s->hf_ph);
        s->hf_pa += s->k_hf * (dry * dry - s->hf_pa);
        if (s->hf_pa < 1e-24f) s->hf_ph = s->hf_pa = 0.0f;
    }
    const float hiss_now = s->hf_pa > 0.0f ? s->rel_w * clampf((s->hf_ph / s->hf_pa - 0.03f) / 0.12f, 0.0f, 1.0f) : 0.0f;

    /* pitch and its retune */
    s->voiced = t0 > 0.0f;
    if (s->voiced) {
        /* A far-off pitch is distrusted: on consonants the tracker locked two or three octaves up for 40-80 ms (a G2
         * voice on the Move, 2026-12-08), a squeal. More than 9 semitones away it is never taken from a hissy frame;
         * upward it must also last 100 ms, downward 30 ms (the false locks are nearly all high). */
        const float m = cher_hz_to_midi(s->sr / t0);
        const int far = s->have_pitch && fabsf(m - s->midi_in) > 9.0f;
        if (s->hiss >= 0.5f && (far || !s->have_pitch)) { s->voiced = 0; s->leap = 0; }
        else if (far && ++s->leap < (int)((m > s->midi_in ? 0.1f : 0.03f) * s->sr)) s->voiced = 0;
        else {
            /* the tracked pitch, smoothed (12 ms): the tracker's period jitters by a few cents, which smears a
             * carrier's upper harmonics into noise (the reference's carriers measure ~45 dB harmonic-to-noise) */
            if (!s->have_pitch || far) { s->midi_in = m; s->have_pitch = 1; }
            else s->midi_in += s->k_pitch * (m - s->midi_in);
            s->leap = 0;
        }
    } else {
        s->leap = 0;
    }
    if (s->voiced) {
        const int note = cher_quantize(s->midi_in, s->p.root, s->p.scale, -1);
        const float goal = s->p.retune * ((float)note - s->midi_in);
        s->corr += s->corr_a * (goal - s->corr);
    }
    /* Noise only where the voice is: a lost pitch on a frame that is not hissy keeps the last note sounding. On a real
     * voice (2026-12-08, a capture on the Move) the tracker lost sung notes for 80-240 ms about once a second, and
     * Breath's noise replacing the carrier there read as cut-outs and grit. */
    {   /* noise comes in over ~11 ms, the voice comes back over ~3 ms */
        const float ug = s->voiced ? 0.0f : s->have_pitch ? hiss_now : 1.0f;
        s->unv += (ug < s->unv ? 0.007f : 0.002f) * (ug - s->unv);
    }

    if (s->mod_on) {                                            /* the followers, every sample */
        const float a = fabsf(in);
        for (int i = 0; i < s->mod.n_src; i++)
            if (s->mod.src[i].type == SP_MS_FOLLOW) s->fol_env[i] += (a - s->fol_env[i]) * (a > s->fol_env[i] ? s->fol_ka[i] : s->fol_kr[i]);
    }
    const int hop = --s->hop_left <= 0;
    if (hop) {
        s->hop_left = SP_HOP;
        s->hop_n++;
        if (s->mod_on) { mod_eval(s, 1); mod_apply(s); }        /* movement first: the envelope below takes it */
        analyse(s);
        if (s->osc.eq && s->p.breath > 0.0f) breath_hop(s);
    }

    /* The voices' tables (their harmonics' levels and phases: the pitch itself moves every sample) are rebuilt on every
     * other hop, all of them, on the hop the pitch tracker did not analyse in (it runs on every other block; with both
     * in one block the heavy blocks were 0.67 ms on the Move against 0.42, 2026-12-08). An inverse FFT a voice: four of
     * them on every hop were a third of Spectral's time. Without a tracker, on even hops. */
    const int rebuild = hop && (s->trk_ago <= 3 * SP_HOP ? s->trk_ago > SP_HOP : (s->hop_n & 1u) == 0u);
    const float base = (s->p.freeze != SP_FREEZE_OFF && s->frozen) ? s->held_midi : s->midi_in + s->corr;
    float cl = 0.0f, cr = 0.0f, pw = 0.0f, pn = 0.0f;
    for (int i = 0; i < SP_VOICES; i++) {
        sp_voice *v = &s->v[i];
        v->amp += s->k_amp * (v->amp_goal - v->amp);
        v->on += s->k_amp * (v->on_goal - v->on);
        pn += v->on * v->on;
        if (v->amp < 1e-4f && v->amp_goal == 0.0f) continue;
        const float m = s->p.harmony == SP_HARM_PADS ? (float)s->pads[i] + s->p.pitch : voice_note(s, v, base);
        v->hz = cher_midi_to_hz(clampf(m, 12.0f, 120.0f));
        if (rebuild) spo_voice_hop(&s->osc, &v->osc, v->hz, 2 * SP_HOP);
        float l, r;
        spo_voice_tick(&s->osc, &v->osc, v->hz, &l, &r);
        cl += v->amp * v->pl * l;
        cr += v->amp * v->pr * r;
        pw += v->amp * v->amp;
    }
    /* the voices sum to about one voice's level (the reference keeps its stack near constant); their Weights act on top */
    if (pn > 1.0f) { const float n = 1.0f / sqrtf(pn); cl *= n; cr *= n; }
    const float pg = pw / (pn > 1.0f ? pn : 1.0f);     /* the stack's power against all voices at unity */
    /* Breath: noise for the unvoiced parts */
    const float nb = s->p.breath * s->unv;
    if (nb > 0.0f) {
        /* in stereo, as wide as the carriers (it was the same noise in both: the reference's breath is as wide as its
         * tone, side 6 dB under mid at Width 50 %) */
        const int at = SP_HOP - s->hop_left;
        const float n = s->osc.eq ? s->br_out[at] : frand(&s->rng) * 1.7320508f;
        const float n2 = s->osc.eq ? s->br_out2[at] : frand(&s->rng) * 1.7320508f;
        const float c = 1.0f - 0.8f * clampf(s->p.width, 0.0f, 1.0f), cq = sqrtf(1.0f - c * c);
        cl = cl * (1.0f - nb) + n * nb;
        cr = cr * (1.0f - nb) + (c * n + cq * n2) * nb;
    }
    /* the voice's envelope on the carrier */
    for (int m = 0; m < s->order; m++) s->k_now[m] += s->k_step[m];
    s->g_now += s->g_step;
    if (s->hop_left == 1) { memcpy(s->k_now, s->k_goal, sizeof s->k_now); s->g_now = s->g_goal; }
    const float wl = s->g_now * lattice(s->lat[0], s->k_now, s->order, cl);
    const float wr = s->g_now * lattice(s->lat[1], s->k_now, s->order, cr);

    /* level: both averages run only while a voice sounds over a signal, so silence and gaps hold the gain. The output is
     * measured as if the voices summed to one at unity, so their own levels (a Weight, a fade, movement) come through as
     * in the reference rather than being levelled away. */
    if (pg > 0.01f && s->env_ms > 1e-6f) {
        s->ref_ms += s->k_lv * (s->env_ms - s->ref_ms);
        s->out_ms += s->k_lv * (0.5f * (wl * wl + wr * wr) / pg - s->out_ms);
    }
    s->makeup += s->k_pitch * (s->makeup_goal - s->makeup);

    s->vol += 0.001f * (s->vol_goal - s->vol);
    s->mix_now += s->k_amp * (clampf(s->p.mix, 0.0f, 1.0f) - s->mix_now);   /* (Mix can move) */
    const float w = s->mix_now;
    float ol = s->vol * (w * s->makeup * wl + (1.0f - w) * dry);
    float orr = s->vol * (w * s->makeup * wr + (1.0f - w) * dry);
    if (s->autolevel) {
        /* Auto Level: the output held at SP_LEVEL_TARGET RMS, level with the other engines, whatever the preset or the
         * voice (the reference follows its input's level, and the Move's mic is quiet: Spectral sat 4-7 dB under Robot
         * and Resynth). A slow RMS that cannot jump more than 6 dB a step and stands still in silence. A peaky preset
         * is held back so that its peaks stay near SP_LEVEL_PEAK: it plays quieter rather than being crushed. No
         * limiter here: the module's look-ahead one takes what is left. Volume comes before and is levelled away. */
        const float p = 0.5f * (ol * ol + orr * orr);
        s->al_pow += (p - s->al_pow) * s->k_al_p;
        if (s->al_pow < 1e-20f) s->al_pow = 0.0f;
        const float pk = fmaxf(fabsf(ol), fabsf(orr));
        if (s->al_pow > 1e-6f) {                                  /* above -60 dBFS: there is sound to level */
            if (s->al_ms < 1e-9f) s->al_ms = fmaxf(s->al_pow, SP_LEVEL_TARGET_MS / 64.0f);   /* the first sound: <= +18 dB */
            const float pin = s->al_pow > 4.0f * s->al_ms ? 4.0f * s->al_ms : s->al_pow;
            s->al_ms += (pin - s->al_ms) * s->k_al_ms;
            if (pk > s->al_max) s->al_max = pk;
            if (--s->al_left <= 0) {
                s->al_left = s->al_block;
                s->al_peak += (s->al_max - s->al_peak) * (s->al_max > s->al_peak ? s->k_pk_a : s->k_pk_r);
                s->al_max = 0.0f;
            }
            float goal = clampf(sqrtf(SP_LEVEL_TARGET_MS / s->al_ms), 0.25f, 24.0f);   /* -12..+27.6 dB */
            if (goal * s->al_peak > SP_LEVEL_PEAK) goal = SP_LEVEL_PEAK / s->al_peak;
            s->al_g += (goal - s->al_g) * (goal < s->al_g ? s->k_al_dn : s->k_al_g);   /* down in 40 ms, up in 150 */
        }
        ol *= s->al_g; orr *= s->al_g;
    }
    *out_l = ol;
    *out_r = orr;
}
