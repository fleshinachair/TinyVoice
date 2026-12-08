/* Copyright (c) 2026 Mathew Taylor — Licensed under GPL-3.0-only */
#include "fft.h"

#include <math.h>

void fft_init(fft_t *f, int nmax)
{
    if (nmax > FFT_MAX_N) nmax = FFT_MAX_N;
    f->nmax = nmax;
    for (int k = 0; k < nmax / 2; k++) {
        double a = 2.0 * 3.14159265358979323846 * (double)k / (double)nmax;
        f->cs[k] = (float)cos(a);
        f->sn[k] = (float)sin(a);
    }
    f->tr[0] = f->ti[0] = 0.0f;
    for (int half = 1; half < nmax; half <<= 1)
        for (int k = 0; k < half; k++) {
            /* (k / len exactly as cs/sn's k * step / nmax: the same values) */
            double a = 2.0 * 3.14159265358979323846 * (double)k / (double)(2 * half);
            f->tr[half + k] = (float)cos(a);
            f->ti[half + k] = (float)sin(a);
        }
}

void fft_run(const fft_t *f, float *re, float *im, int n, int inverse)
{
    if (n < 2 || n > f->nmax) return;
    /* bit reversal */
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    const float sg = inverse ? 1.0f : -1.0f;
    for (int i = 0; i < n; i += 2) {                     /* len 2: the twiddle is 1 */
        const float xr = re[i + 1], xi = im[i + 1];
        re[i + 1] = re[i] - xr; im[i + 1] = im[i] - xi;
        re[i] += xr;            im[i] += xi;
    }
    if (n >= 4)
        for (int i = 0; i < n; i += 4) {                 /* len 4: 1 and sg * i */
            float xr = re[i + 2], xi = im[i + 2];
            re[i + 2] = re[i] - xr; im[i + 2] = im[i] - xi;
            re[i] += xr;            im[i] += xi;
            xr = -sg * im[i + 3]; xi = sg * re[i + 3];
            re[i + 3] = re[i + 1] - xr; im[i + 3] = im[i + 1] - xi;
            re[i + 1] += xr;            im[i + 1] += xi;
        }
    for (int len = 8; len <= n; len <<= 1) {
        const int half = len >> 1;
        const float *tr = f->tr + half, *ti = f->ti + half;
        for (int i = 0; i < n; i += len) {
            float *ar = re + i, *ai = im + i, *br = re + i + half, *bi = im + i + half;
            for (int k = 0; k < half; k++) {
                const float wr = tr[k], wi = sg * ti[k];
                const float xr = br[k] * wr - bi[k] * wi;
                const float xi = br[k] * wi + bi[k] * wr;
                br[k] = ar[k] - xr; bi[k] = ai[k] - xi;
                ar[k] += xr;        ai[k] += xi;
            }
        }
    }
}
