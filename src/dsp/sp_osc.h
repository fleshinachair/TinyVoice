/* Copyright (c) 2026 Mathew Taylor — Licensed under GPL-3.0-only */
/*
 * Spectral's carriers: the 15 Characters, each with two macros (Shape, Color), per voice, stereo.
 *
 *   tonal     Unison, Choral, Contour, Oracle, Poly-Sync, Pulsar, Harmonic, Vocoid, Droid, Mecha, Corrupt: one
 *             single-cycle wavetable per voice, rebuilt every hop from the Character's harmonic recipe (a shared
 *             spectrum, then the voice's own formants in Hz and its band limit), read by 1..SPO_R readers
 *             (unison stacks: detune, drift, pan). Old and new table crossfade over the hop.
 *   texture   Static (crackle into noise), Liquid (bubbles on the voice's harmonics), Alloy (inharmonic FM),
 *             Data (an LFSR clocked from the pitch): in the time domain.
 *
 * The recipes follow the reference's measured carriers (the lab's ev_carrier.py: harmonic levels, noise share,
 * stereo, modulation at Shape x Color in {0, .5, 1}^2); see docs/spectral.md. Every carrier is near unit RMS.
 */
#ifndef TINYVOICE_SP_OSC_H
#define TINYVOICE_SP_OSC_H

#include <stdint.h>
#include "fft.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SPO_TAB  1024                   /* the shared spectrum's length (Poly-Sync's drawn wave): harmonics up to SPO_H */
#define SPO_TABMAX (4 * SPO_TAB)        /* a voice's tables: 1, 2 or 4 x SPO_TAB, so its highest harmonic is at most 1/8 of
                                         * the length (linear reads: images 40-60 dB down; see spo_voice_hop) */
#define SPO_H    (SPO_TAB / 2 - 1)
#define SPO_JHOPS 4                     /* hops between moves of the stereo wander */
#define SPO_R    8                      /* readers (unison) / grains per voice */
#define SPO_AL   8                      /* Alloy's partials */

typedef struct {
    float tab[2][SPO_TABMAX + 1];       /* the table now and the one before it (+1: wrap for interpolation) */
    float tabr[2][SPO_TABMAX + 1];         /* the right channel's: the same harmonics at their own wandering phases */
    float jl[SPO_H + 1], jr[SPO_H + 1]; /* each harmonic's slow phase wander, left and right (radians) */
    float rl[SPO_H + 1][2], rr[SPO_H + 1][2];   /* the turns they make (cos, sin), the mean spread included */
    int   jn;                           /* hops since they were moved (they move every SPO_JHOPS) */
    float ju;                           /* the spread they were made for */
    int   jk;                           /* the highest harmonic they have been made for */
    int   cur;
    int   tn[2];                        /* each table's length (SPO_TAB, 2 or 4 x) */
    float xf, xf_step;                  /* crossfade old -> new over a hop */
    int   n_read;
    float ph[SPO_R];                    /* reader phases 0..1 */
    float cents[SPO_R];                 /* each reader's fixed detune */
    float drift[SPO_R], drift_ph[SPO_R], drift_rate[SPO_R];
    float pl[SPO_R], pr[SPO_R];         /* reader pans */
    uint32_t rng;
    /* textures and post */
    float g_ph[SPO_R], g_hz[SPO_R], g_chirp[SPO_R], g_amp[SPO_R], g_dec[SPO_R], g_pl[SPO_R], g_pr[SPO_R];
    float next_grain;                   /* samples to the next grain / crackle */
    float crack[2];                     /* crackle tails */
    float hp[2], lp[2], bp[2][2];       /* noise filters */
    float gate, gate_goal, gate_left;   /* Static's bursts */
    float hold[2], hold_left;           /* Corrupt's sample-and-hold */
    float fm_m, am_ph;                  /* Alloy */
    float al_ph[SPO_AL];                /* Alloy: the bar's partials */
    float lfsr_ph; uint32_t lfsr;       /* Data */
} spo_voice;

typedef struct {
    float sr;
    fft_t fft;                          /* its own, sized SPO_TABMAX (the engine's is sized for its analysis) */
    int   character;
    float shape, color, detune, width;
    int   dirty;                        /* the shared spectrum needs rebuilding */
    const float *eq;                    /* NULL, or eq_n amplitude gains at 0, eq_hz, 2 eq_hz, ... Hz: what the harmonics
                                         * take after the unit-RMS levelling */
    float eq_hz;
    int   eq_n;
    float cre[SPO_H + 1], cim[SPO_H + 1];   /* the Character's shared spectrum (harmonic 1..SPO_H) */
    float re[SPO_TABMAX], im[SPO_TABMAX];   /* scratch */
    float lk[SPO_H + 1];                /* log2(k): a harmonic's place on the formants' log-frequency axis */
} spo_t;

void  spo_init(spo_t *o, float sr);
/* The Character and its macros (once a block; cheap when nothing changed). detune and width are 0..1. */
void  spo_set(spo_t *o, int character, float shape, float color, float detune, float width);
void  spo_voice_init(spo_voice *v, uint32_t seed);
/* Once a hop per sounding voice, before its ticks: rebuild its table for this pitch. */
void  spo_voice_hop(spo_t *o, spo_voice *v, float hz, int hop);
/* One sample of the voice's carrier at hz. */
void  spo_voice_tick(spo_t *o, spo_voice *v, float hz, float *l, float *r);
/* Is the Character a texture (no wavetable)? */
int   spo_is_texture(int character);

#ifdef __cplusplus
}
#endif
#endif
