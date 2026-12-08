/* Copyright (c) 2026 Mathew Taylor — Licensed under GPL-3.0-only */
/*
 * Spectral: TinyVoice's fifth engine, an LPC vocoder with a synth carrier, modelled on a reference plugin (its
 * laws measured offline in the calibration lab, outside this repo). The voice is analysed, a synth plays at the
 * voice's retuned pitch, and the voice's spectral envelope is put back on the synth:
 *
 *   pitch     the shared tracker's period (cher) -> MIDI -> retuned to the scale (Retune = how much of the
 *             distance to the nearest scale note is removed, linear in cents; Speed = how fast) -> + Pitch
 *   voices    up to 4 (Harmony): each a note offset from the retuned pitch, its own pan; MIDI Pads = the held
 *             pads' own notes
 *   carrier   per voice, the Character (sp_osc.c: 15 Characters, two macros each, Shape and Color): a wavetable
 *             rebuilt every hop (band-limited, stereo) or a time-domain texture
 *   envelope  every SP_HOP samples: an FFT of the last SP_N input samples, Formant (the power spectrum read at
 *             f / 2^(st/12)), Tilt, then Blur / Freeze (the spectrum held or smoothed over time), back to an
 *             autocorrelation and Levinson-Durbin: an all-pole filter of order set by Resolution
 *   filter    the carrier through that all-pole lattice (one per channel), its coefficients glided per sample
 *   breath    on unvoiced input, noise in place of the carrier (Breath)
 *   output    Mix (dry / wet), Volume
 *   movement  a converted preset's moving modulators (sp_mod): LFOs and drawn curves on the host's beat grid, input
 *             followers and the macros they drive, added to the controls once a hop
 *
 * Latency is ours, not the reference's 80 ms: about half the analysis window.
 * Fixed-size state, no allocation: sp_init sizes everything.
 */
#ifndef TINYVOICE_SPECTRAL_H
#define TINYVOICE_SPECTRAL_H

#include <stdint.h>
#include "fft.h"
#include "sp_osc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SP_N          1024              /* analysis window, samples */
#define SP_HOP        128               /* envelope update period, samples */
#define SP_ORDER_MAX  96                /* the all-pole order's ceiling */
#define SP_VOICES     4
#define SP_NCHAR      15

/* The Characters, in the reference manual's order: Natural, Synthetic, Texture. */
enum {
    SP_UNISON = 0, SP_CHORAL, SP_CONTOUR, SP_ORACLE,                         /* Natural */
    SP_POLYSYNC, SP_PULSAR, SP_HARMONIC, SP_VOCOID, SP_DROID, SP_MECHA,      /* Synthetic */
    SP_CORRUPT, SP_STATIC, SP_LIQUID, SP_ALLOY, SP_DATA                      /* Texture */
};
enum { SP_FAM_NATURAL = 0, SP_FAM_SYNTHETIC, SP_FAM_TEXTURE };
int sp_family(int character);

/* Harmony: which voices sound (offsets in semitones from the retuned pitch) */
enum { SP_HARM_OFF = 0, SP_HARM_OCTAVE, SP_HARM_FIFTH, SP_HARM_OCT5, SP_HARM_MAJ, SP_HARM_MIN, SP_HARM_SEVENTH,
       SP_HARM_PADS, SP_HARM_PRESET, SP_HARM_COUNT };
/* Harmony = Preset: up to four voices with their own settings (a preset's "sp_voices"; empty = one voice) */
typedef struct {
    float interval;        /* semitones (sp_steps_to_st of the reference's steps), applied in the scale: snap, add, snap
                            * again (ties down) */
    float octave;          /* -2..2 */
    float level;           /* the reference's Weight 0..2 (0 = off, 1 = unity; the gain law is measured: sp_weight_gain) */
    float pan;             /* -1..1 */
    int   fixed;           /* 1: a fixed note, C4 + interval + octave, whatever is sung */
} sp_pv;
#define SP_VOICES_STR 160                 /* "interval,octave,level,pan,fixed;..." */
#define SP_EQ_BANDS   30                  /* a preset's EQ on the voice's envelope ("sp_eq"), 55 Hz .. 18.7 kHz */
#define SP_EQ_STR     256                 /* "db,db,..." */
/* Movement ("sp_mod"): sources that move (an LFO or a drawn curve on the beat grid, a follower of the input's level, or
 * a macro that those drive) and routes that add amount x source to a control, once a hop. The laws are the reference's,
 * measured in the lab: an LFO / curve gives 0..1 (sine and triangle start mid-way rising, the ramp falls, the square is
 * high for its first half), its Level scales it and below 0 turns it upside down (|level| x (1 - v)); a follower reads
 * the input's peak (attack / release time constants), about 0.70 x peak^0.54 x its level; a macro is its own value plus
 * what drives it, clamped 0..1. Routes are unipolar (amount x v) or bipolar (amount x (2v - 1)). */
#define SP_MOD_SRC    8
#define SP_MOD_ROUTES 24
#define SP_CURVE_N    64                  /* a curve's cycle, sampled */
#define SP_MOD_STR    2048
enum { SP_MS_NONE = 0, SP_MS_LFO, SP_MS_CURVE, SP_MS_FOLLOW, SP_MS_MACRO };
enum { SP_MD_SHAPE = 0, SP_MD_COLOR, SP_MD_FORMANT, SP_MD_RES, SP_MD_TILT, SP_MD_WIDTH, SP_MD_BLUR, SP_MD_BREATH, SP_MD_MIX,
       SP_MD_DETUNE, SP_MD_PITCH, SP_MD_EQ_OFFSET, SP_MD_EQ_SCALE,
       SP_MD_V_LEVEL, SP_MD_V_PAN = SP_MD_V_LEVEL + SP_VOICES, SP_MD_V_OCTAVE = SP_MD_V_PAN + SP_VOICES,
       SP_MD_V_INTERVAL = SP_MD_V_OCTAVE + SP_VOICES,
       SP_MD_SOURCE = SP_MD_V_INTERVAL + SP_VOICES,       /* + n: into source n (a macro), in its own 0..1 */
       SP_MD_COUNT = SP_MD_SOURCE + SP_MOD_SRC };
typedef struct {
    int   type;            /* SP_MS_* */
    float rate;            /* LFO / curve: beats per cycle (> 0) or -Hz (< 0); follower: attack, s */
    float release;         /* follower: release, s */
    float level;           /* LFO / curve -1..1, follower 0..2; macro: its own value 0..1 */
    int   shape;           /* LFO: 0 sine, 1 triangle, 2 ramp (falling), 3 square; follower: 1 = inverted */
    float random;          /* LFO: 0..1 of a smooth random wander mixed in */
    uint8_t curve[SP_CURVE_N];   /* curve: one cycle, 0..255 = 0..1 */
} sp_msrc;
typedef struct { int src, dst, bipolar; float amount; } sp_route;    /* amount: in the control's own units */
typedef struct {
    int n_src, n_route;
    sp_msrc src[SP_MOD_SRC];
    sp_route route[SP_MOD_ROUTES];
    int   eq_on;                       /* an EQ that moves: these bands, shifted by offset (+-1 = +-15 bands, up when
                                        * positive) and scaled (0..2), added to sp_eq */
    float eq_raw[SP_EQ_BANDS], eq_offset, eq_scale;
} sp_mod;
#define SP_HOLD_HOPS  16                  /* Freeze Hold takes its snapshot after this many voiced hops in a row */
/* Freeze: off, hold the envelope and pitch, or take a new snapshot every quarter / eighth / sixteenth note */
enum { SP_FREEZE_OFF = 0, SP_FREEZE_HOLD, SP_FREEZE_4, SP_FREEZE_8, SP_FREEZE_16, SP_FREEZE_2, SP_FREEZE_1, SP_FREEZE_COUNT };
/* Scale (Setup page) */
enum { SP_SCALE_CHROMATIC = 0, SP_SCALE_MAJOR, SP_SCALE_MINOR, SP_SCALE_PENTA, SP_SCALE_DORIAN, SP_SCALE_COUNT };

typedef struct {
    int   character;       /* SP_UNISON .. SP_DATA */
    float shape, color;    /* 0..1, the Character's two macros */
    float formant;         /* semitones -24..+24 */
    float resolution;      /* 0..1 */
    int   harmony;         /* SP_HARM_* */
    int   freeze;          /* SP_FREEZE_* */
    float mix;             /* 0..1 dry / wet */
    int   root;            /* 0..11, C = 0 */
    int   scale;           /* SP_SCALE_* */
    float retune;          /* 0..1: the share of the distance to the scale note removed */
    float speed_ms;        /* 0..250: how fast */
    float tilt;            /* -1..1: Sculpt tilt */
    float pitch;           /* semitones -24..+24 */
    float detune;          /* 0..1 */
    float width;           /* 0..1 */
    float breath;          /* 0..1 */
    float blur;            /* 0..1 (1 = held) */
    float volume_db;       /* -24..+12 */
    int   n_pv;            /* Harmony = Preset: its voices */
    sp_pv pv[SP_VOICES];
    float eq_db[SP_EQ_BANDS];   /* gain per band, -24..24 dB; all 0 = none */
} sp_params;

typedef struct {
    float st;              /* the voice's offset from the retuned pitch, semitones */
    float pl, pr;          /* pan gains */
    float amp, amp_goal;   /* fades a voice in / out (with its Weight's gain) */
    float on, on_goal;     /* 1 while it is one of the voices, whatever its Weight: the stack is levelled by these */
    float octave;          /* Preset voices: octave shift in semitones, and the fixed flag */
    int   fixed;
    float hz;              /* its frequency now */
    spo_voice osc;         /* its carrier (sp_osc.h) */
} sp_voice;

typedef struct {
    float sr;
    sp_params p;
    fft_t fft;
    /* analysis */
    float ring[SP_N];      /* the last SP_N input samples */
    int   wpos, hop_left;
    float win[SP_N];
    float re[SP_N], im[SP_N];
    float pow_now[SP_N / 2 + 1];     /* this hop's power spectrum, after Formant and Tilt */
    float pow_env[SP_N / 2 + 1];     /* after Blur / Freeze: what the filter is fitted to */
    float pow_was[SP_N / 2 + 1];     /* the envelope before this hop's update (the release's scratch) */
    float k_rel;                     /* the release: the most the envelope's power may fall in one hop */
    /* made once (sp_init) or when their setting moves, not every hop */
    float lagw[SP_ORDER_MAX + 1];    /* the Gaussian lag window */
    short bar_b0[16], bar_b1[16];    /* the screen's 16 bands, in bins */
    float tilt_pw[SP_N / 2 + 1];     /* Tilt's power gain per bin, for tilt_at */
    float tilt_at;                   /* (-2: not made yet) */
    unsigned hop_n;                  /* hops so far */
    int   trk_ago;                   /* samples since the pitch tracker last analysed (sp_tracker_ran) */
    float rel_w;                     /* 1, or under 1 while the release holds the envelope up (the input fell away) */
    /* the hiss now: a 5 ms share of the (delayed, envelope-aligned) input above ~2 kHz, two 1-pole high-passes */
    float hf_a, k_hf, hf_x1, hf_y1, hf_x2, hf_y2, hf_ph, hf_pa;
    int   have_env, frozen;
    double clock;          /* samples on the host's beat grid (sp_set_beat), else since start: the synced snapshots */
    float  beat_len;       /* samples per beat at the host tempo */
    long   last_div;       /* the division the last snapshot was taken in */
    /* the all-pole lattice: reflection coefficients now and their goal, gain now and goal */
    int   order;             /* coefficients in use (the fractional order, rounded up) */
    float order_frac;        /* the last one's share 0..1: Resolution turns smoothly, never in steps */
    int   order_force;     /* > 0: this order whatever Resolution says (calibration only: sp_force_order) */
    float k_now[SP_ORDER_MAX], k_goal[SP_ORDER_MAX], k_step[SP_ORDER_MAX];
    float g_now, g_goal, g_step;
    float lat[2][SP_ORDER_MAX + 1];  /* lattice state per channel */
    /* pitch */
    float midi_in;         /* the voice's pitch (MIDI), last voiced, smoothed */
    float k_pitch;
    int   have_pitch;
    int   leap;             /* samples a far-higher pitch has lasted */
    float corr;            /* the retune correction now, semitones */
    float corr_a;          /* per-sample slew coefficient (Speed) */
    int   voiced;
    float held_midi;       /* Freeze: the pitch it holds */
    int   pads[SP_VOICES], n_pads;
    sp_voice v[SP_VOICES];
    spo_t osc;             /* the Character, shared by the voices */
    float k_amp;
    /* breath and mix */
    float unv;             /* 0 voiced .. 1 unvoiced, smoothed */
    float hiss;            /* 0 a low, voice-like frame .. 1 a hissy one (energy above 2 kHz), once a hop */
    float dry[SP_N];       /* the dry path, delayed by the wet's latency */
    int   dpos, dry_lat;
    float vol, vol_goal;
    /* levelling: the wet follows the level of the segment the envelope was taken from (the reference holds its output
     * near the input's level whatever the Character or settings) */
    float eq_db[SP_EQ_BANDS];            /* the EQ the tables below were made for, */
    float eq_res;                        /* at this Resolution (its smoothing) */
    int   eq_tex;                        /* and before the fit (a texture, Oracle) or on the carrier */
    float eq_pw[SP_N / 2 + 1];           /* its power gain per bin */
    float eq_car[SP_N / 2 + 1];          /* its amplitude gain per bin, for the carrier */
    int   eq_on, eq_pre;                 /* an EQ at all; applied before the fit (textures) */
    /* Breath under an EQ on the carrier: noise made a hop at a time with the EQ's shape (random phases, 2 x SP_HOP
     * frames, sqrt-Hann, overlap-added) */
    float br_g[SP_HOP + 1];              /* amplitude per bin */
    float br_win[2 * SP_HOP];
    float br_ola[SP_HOP], br_out[SP_HOP], br_ola2[SP_HOP], br_out2[SP_HOP];   /* (2: a second, independent stream) */
    float env_ms;          /* that segment's mean square */
    float ref_ms, out_ms;  /* both averaged alike */
    float makeup, makeup_goal, k_lv;
    /* Auto Level (the module turns it on; off here so the calibration compares with the reference untouched): the
     * output held at SP_LEVEL_TARGET RMS whatever the preset or the voice, peaky ones held back (SP_LEVEL_PEAK) */
    int   autolevel;
    float al_pow, al_ms, al_g, al_peak, al_max, k_al_p, k_al_ms, k_al_g, k_al_dn, k_pk_a, k_pk_r;
    int   al_block, al_left;
    int   hold_hops;       /* Freeze Hold: voiced hops in a row so far */
    uint32_t rng;
    /* the 16-bar envelope the screen draws (0..1), refreshed every hop */
    float bars[16];
    /* movement (sp_mod) */
    sp_mod mod;
    int    mod_on;
    sp_params base;                      /* the controls as set, before movement (s->p is after) */
    float  ms_val[SP_MOD_SRC];           /* each source now, 0..1 */
    double ms_cyc[SP_MOD_SRC];           /* Hz sources: cycles so far */
    float  fol_env[SP_MOD_SRC], fol_ka[SP_MOD_SRC], fol_kr[SP_MOD_SRC];
    float  eq_mix[SP_EQ_BANDS];          /* sp_eq plus the moving EQ */
    float  mix_now;
} sp_t;

void  sp_init(sp_t *s, float sample_rate);
void  sp_set(sp_t *s, const sp_params *p);           /* once a block */
void  sp_set_bpm(sp_t *s, float bpm);
/* The host transport at this block's start, in beats (< 0 = stopped: the engine keeps its own count). */
void  sp_set_beat(sp_t *s, double beat);
void  sp_set_pads(sp_t *s, const int *notes, int n); /* held pads, oldest first (Harmony = MIDI Pads) */
/* The pitch tracker analysed at this sample (call before sp_tick): its work and the voices' table rebuilds then
 * fall in different blocks. */
void  sp_tracker_ran(sp_t *s);

/* One sample: in (mono), t0 = the tracked input period in samples now (0 unvoiced). */
void  sp_tick(sp_t *s, float in, float t0, float *out_l, float *out_r);
int   sp_latency(const sp_t *s);
int   sp_voices(const sp_t *s);                      /* voices sounding */
/* Harmony = Preset's voices as text and back. parse: 0 ok (an empty text = none), -1 not understood (n unchanged). */
int   sp_voices_parse(const char *text, sp_pv *pv, int *n);
int   sp_voices_format(const sp_pv *pv, int n, char *buf, int buf_len);
/* The preset EQ as text and back. parse: 0 ok (empty = flat), -1 not understood (db unchanged). */
int   sp_eq_parse(const char *text, float *db);
int   sp_eq_format(const float *db, char *buf, int buf_len);
/* Movement as text and back ("L,beats,level,shape,random;C,beats,level,<hex>;F,attack,release,level,invert;M,value;
 * R,src,control,amount,bipolar;E,offset,scale,db x 30"). parse: 0 ok (empty = none), -1 not understood (m unchanged). */
int   sp_mod_parse(const char *text, sp_mod *m);
int   sp_mod_format(const sp_mod *m, char *buf, int buf_len);
void  sp_set_mod(sp_t *s, const sp_mod *m);          /* once a block, like sp_set (copies only when it changed) */
float sp_weight_gain(float weight);                 /* a voice's Weight 0..2 -> its gain (the reference's, measured) */
/* The reference's intervals and Pitch count steps of a major scale, linearly between steps (measured: +1 = 2 semitones,
 * +3 = 5, +7 = 12, -2 = -3; down the scale below the root). Steps -> semitones and back. */
float sp_steps_to_st(float steps);
float sp_st_to_steps(float st);
/* The voices' semitone offsets for a Harmony choice (n written, at most SP_VOICES). */
int   sp_harmony_offsets(int harmony, float *st);
/* Calibration: fit the envelope with this all-pole order (0..SP_ORDER_MAX) whatever Resolution says; < 0 undoes it. */
void  sp_force_order(sp_t *s, int order);
void  sp_set_autolevel(sp_t *s, int on);

#ifdef __cplusplus
}
#endif
#endif
