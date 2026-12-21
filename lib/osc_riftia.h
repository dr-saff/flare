/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* RIFTIA: 16-partial non-Western / dissonant additive & ensemble oscillator inspired by the
 * 4ms Ensemble Oscillator. Fits completely inside voice_t.plaits_storage (0 B extra SRAM).
 * Optimized for AC7911B FPU: reuses rings::lut_sine (4096-pt float sine already in Flash,
 * -74 dB direct lookup), loop-inverted register-resident 24-sample inner loops at -O2,
 * polynomial detune (zero fm_exp2f), and active-partial culling.
 * Strict single-precision float only (no double literals/calls, no 64-bit mul beside load). */
#pragma once
#include <stdint.h>
#include "fastmath.h"
#include "rings_dsp.h"

#define RIFTIA_N          16
#define RIFTIA_N_TUNINGS  18

/* 18 curated partial ratio tables (Q8.8 fixed-point: ratio * 256, 576 B Flash):
 * Western 12-TET + non-tempered historical tunings (JUST, PYTHAG, MEANTN) + modal/symmetric/chromatic
 * (12-TET CHROM & 5-limit Just J.CHRM) morphing into non-Western & inharmonic partial worlds (10..17). */
static const uint16_t RIFTIA_RATIOS[RIFTIA_N_TUNINGS][RIFTIA_N] = {
    /* 0  12-TET  Western 12-TET Major/Ionian harmonic voicing */
    { 256, 323, 384,  512,  575,  645,  767,  967, 1024, 1149, 1290, 1534, 1933, 2048, 2580, 3069 },
    /* 1  JUST    Non-tempered 5-limit Just Intonation (beatless 5/4 M3, 3/2 P5, 9/4, 15/4) */
    { 256, 320, 384,  512,  576,  640,  768,  960, 1024, 1152, 1280, 1536, 1920, 2048, 2560, 3072 },
    /* 2  PYTHAG  Non-tempered 3-limit Pythagorean (pure 3/2 fifths & bright 81/64 thirds) */
    { 256, 288, 324,  384,  512,  576,  648,  768,  864, 1024, 1152, 1296, 1536, 1728, 2048, 3072 },
    /* 3  MEANTN  Non-tempered Quarter-Comma Meantone (pure 5/4 thirds, warm narrow 5^(1/4) fifths) */
    { 256, 320, 383,  512,  572,  640,  766,  957, 1024, 1145, 1280, 1531, 1914, 2048, 2560, 3062 },
    /* 4  MINOR   Western 12-TET Natural Minor/m9 voicing */
    { 256, 304, 384,  512,  575,  609,  767,  912, 1024, 1149, 1218, 1534, 1825, 2048, 2435, 3069 },
    /* 5  FIFTHS  Western 12-TET open stacked 4ths/5ths & octaves */
    { 256, 342, 384,  512,  575,  683,  767, 1024, 1149, 1367, 1534, 2048, 2299, 2734, 3069, 4096 },
    /* 6  WHOLE   Western 12-TET Whole-Tone / impressionist symmetric scale */
    { 256, 287, 323,  362,  406,  456,  512,  575,  645,  724,  813,  912, 1024, 1290, 1625, 2048 },
    /* 7  DIMIN   Western 12-TET Diminished / symmetric minor-3rds */
    { 256, 304, 362,  431,  512,  609,  724,  861, 1024, 1218, 1448, 1722, 2048, 2435, 2896, 3444 },
    /* 8  CHROM   Western 12-TET Chromatic (all 12 semitones + upper extensions) */
    { 256, 271, 287,  304,  323,  342,  362,  384,  406,  431,  456,  483,  512,  575,  645,  767 },
    /* 9  J.CHRM  Non-tempered 5-limit Just Chromatic (1/1, 16/15, 9/8, 6/5, 5/4, 4/3, 45/32, 3/2, 8/5, 5/3, 9/5, 15/8, 2, 9/4, 5/2, 3) */
    { 256, 273, 288,  307,  320,  341,  360,  384,  410,  427,  461,  480,  512,  576,  640,  768 },
    /* 10 GOURD   (k+1)^0.76 compressed hollow wood/marimba */
    { 256, 379, 517,  643,  778,  916, 1052, 1190, 1336, 1485, 1644, 1805, 1974, 2145, 2330, 2522 },
    /* 11 PELOG   asymmetric Javanese Pelog shadow ratios */
    { 256, 276, 317,  384,  417,  507,  550,  635,  771,  835, 1014, 1101, 1272, 1541, 2022, 2547 },
    /* 12 SLENDRO equidistant 5-tone stretched metallophone */
    { 256, 294, 338,  389,  448,  515,  591,  681,  783,  901, 1037, 1193, 1372, 1577, 1815, 2086 },
    /* 13 OASIS   pure consonant harmonic overtone series 1..16 */
    { 256, 512, 768, 1024, 1280, 1536, 1792, 2048, 2304, 2560, 2816, 3072, 3328, 3584, 3840, 4096 },
    /* 14 BOHLEN  Bohlen-Pierce 3^(k/13) tritave non-octave */
    { 256, 302, 358,  422,  502,  594,  704,  768,  909, 1075, 1270, 1503, 1779, 2107, 2304, 2714 },
    /* 15 CHLADNI physical circular plate & free-bar modes */
    { 256, 407, 548,  589,  678,  748,  809,  896,  922, 1039, 1085, 1178, 1306, 1395, 1567, 1766 },
    /* 16 PRIME   dense prime & 7/11/13-limit metallic clang */
    { 256, 340, 428,  596,  684,  940, 1108, 1452, 1620, 1964, 2476, 2637, 3149, 3507, 3661, 4019 },
    /* 17 GOLDEN  irrational phi-spiral partial cloud */
    { 256, 325, 414,  527,  670,  852, 1084, 1379, 1755, 2022, 2232, 2586, 2839, 3226, 3610, 4070 }
};

/* Divergent per-partial detune directions (-100..+100 -> -1..+1): opposing signs with uneven spread. */
static const int8_t RIFTIA_DET_DIR[RIFTIA_N] = {
    0, -85, 92, -64, 100, -95, 72, -58, 88, -100, 68, -82, 96, -74, 84, -90
};

typedef struct {
    uint32_t ph[RIFTIA_N];
    float amp[RIFTIA_N];
    float prev_s[RIFTIA_N];
    float drift_ph[RIFTIA_N];
    float spec_ratio[RIFTIA_N];
    float spec_amp[RIFTIA_N];
    float note_f;
    float last_note_f;
    float f0_cache;
    float k[4];      /* 0=CENTR, 1=SHAPE, 2=TUNING, 3=DETUNE */
    float bumps;     /* SELECT: 0..1 spectral comb peaks */
    float twist;     /* ALGORITHM: 0..1 EnOsc-inspired Phase-Warp -> Cross-FM -> Soft Fold */
    float dc_x, dc_y;
    uint8_t spec_dirty;
} osc_riftia_t;

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define RIFTIA_MINSIZE __attribute__((minsize, noinline))
#endif
#endif
#ifndef RIFTIA_MINSIZE
#define RIFTIA_MINSIZE
#endif

static RIFTIA_MINSIZE void riftia_eval_spectrum(float centr, float shape, float tuning, float detune, float bumps,
                                                float out_ratio[RIFTIA_N], float out_amp[RIFTIA_N])
{
    const float *lut = rings_sine_lut();
    float ft = fm_clampf(tuning, 0.0f, 1.0f) * (float)(RIFTIA_N_TUNINGS - 1);
    int i0 = (int)ft;
    float tf, width, inv_w, d_curve, n_peaks, max_a = 0.001f;
    int k;
    if (i0 >= RIFTIA_N_TUNINGS - 1) { i0 = RIFTIA_N_TUNINGS - 2; tf = 1.0f; }
    else { tf = ft - (float)i0; }
    width = 0.46f - 0.37f * fm_clampf(shape, 0.0f, 1.0f);
    inv_w = 1.0f / width;
    d_curve = detune * (0.25f + 0.75f * detune) * (1.85f / 1200.0f); /* octaves per unit DET_DIR */
    n_peaks = (1.0f + bumps * 5.0f) * 4096.0f;

    for (k = 0; k < RIFTIA_N; k++) {
        float r0 = (float)RIFTIA_RATIOS[i0][k] * (1.0f / 256.0f);
        float r1 = (float)RIFTIA_RATIOS[i0 + 1][k] * (1.0f / 256.0f);
        float base_r = r0 + (r1 - r0) * tf;
        /* Fast 2-term 2^x Taylor (<0.5 cent error over +-2 st, zero fm_exp2f calls) */
        float x = (float)RIFTIA_DET_DIR[k] * d_curve;
        float det_mul = 1.0f + x * (0.693147f + 0.240226f * x);
        float u = (float)k * (1.0f / (float)(RIFTIA_N - 1));
        float d = (u - centr) * inv_w;
        float d2 = d * d;
        float a = 1.0f / (1.0f + d2 * (1.0f + 0.45f * d2));
        if (k == 0) {
            float anchor = 0.32f * (1.0f - 0.55f * centr);
            if (a < anchor) a = anchor;
        }
        if (bumps > 0.005f) {
            uint32_t ci = ((uint32_t)(int32_t)((u - centr) * n_peaks) + 1024u) & 4095u;
            float comb = 0.5f + 0.5f * lut[ci];
            a *= 1.0f - bumps * 0.88f * (1.0f - comb);
        }
        if (a > max_a) max_a = a;
        out_ratio[k] = base_r * det_mul;
        out_amp[k] = a;
    }
    {
        float inv_max = 1.0f / max_a;
        for (k = 0; k < RIFTIA_N; k++) out_amp[k] *= inv_max;
    }
}

static RIFTIA_MINSIZE void osc_riftia_init(osc_riftia_t *s)
{
    int k;
    for (k = 0; k < RIFTIA_N; k++) {
        s->ph[k] = (uint32_t)(k * 2654435761u);
        s->amp[k] = 0.0f;
        s->prev_s[k] = 0.0f;
        s->drift_ph[k] = (float)k * 0.0618034f;
    }
    s->note_f = 60.0f;
    s->last_note_f = -1000.0f;
    s->f0_cache = 261.6256f;
    s->k[0] = 0.35f; s->k[1] = 0.40f; s->k[2] = 0.14f; s->k[3] = 0.25f;
    s->bumps = 0.0f;
    s->twist = 0.30f;
    s->dc_x = 0.0f;
    s->dc_y = 0.0f;
    s->spec_dirty = 1u;
}

static RIFTIA_MINSIZE void osc_riftia_set_params(osc_riftia_t *s, float k0, float k1, float k2, float k3,
                                                 float bumps, float twist)
{
    float nk0 = fm_clampf(k0, 0.0f, 1.0f);
    float nk1 = fm_clampf(k1, 0.0f, 1.0f);
    float nk2 = fm_clampf(k2, 0.0f, 1.0f);
    float nk3 = fm_clampf(k3, 0.0f, 1.0f);
    float nb  = fm_clampf(bumps, 0.0f, 1.0f);
    if (nk0 != s->k[0] || nk1 != s->k[1] || nk2 != s->k[2] || nk3 != s->k[3] || nb != s->bumps) {
        s->k[0] = nk0; s->k[1] = nk1; s->k[2] = nk2; s->k[3] = nk3;
        s->bumps = nb;
        s->spec_dirty = 1u;
    }
    s->twist = fm_clampf(twist, 0.0f, 1.0f);
}

static inline void osc_riftia_set_note(osc_riftia_t *s, float note_f)
{
    s->note_f = fm_clampf(note_f, 12.0f, 116.0f);
}

static inline void osc_riftia_note_on(osc_riftia_t *s, float note_f)
{
    s->note_f = fm_clampf(note_f, 12.0f, 116.0f);
}

/* Hot per-block DSP render: compiled at full -O2 (NEVER minsize!), loop-inverted so each active partial
 * stays completely in CPU/FPU registers across all 24 samples using rings::lut_sine[4096] direct lookup. */
static __attribute__((noinline)) void osc_riftia_render(osc_riftia_t *__restrict s, float *__restrict out, int n, float sr)
{
    const float *__restrict lut = rings_sine_lut();
    float freqs[RIFTIA_N], tgt_amp[RIFTIA_N];
    float prev_buf[24];
    float f0;
    float inv_sr = 1.0f / (sr > 1.0f ? sr : 44100.0f);
    float hz_to_u32 = 4294967296.0f * inv_sr;
    float nyq_lo = 0.38f * sr, nyq_hi = 0.46f * sr;
    float inv_nyq_span = 1.0f / (nyq_hi - nyq_lo);
    float inv_n = 1.0f / (float)(n > 0 ? n : 1);
    float det = s->k[3];
    float drift_depth = det * det * 0.017f;
    float drift_speed = (0.18f + det * 1.45f) * (float)n * inv_sr;
    float sum_sq = 0.0f, norm;
    float tw = s->twist;
    /* Pre-scaled phase-modulation gains in u32 phase units (2^32 / 2*pi = 683565275.0f) */
    float self_u32 = fm_clampf(tw * 2.6f, 0.0f, 1.0f) * (0.46f * 683565275.0f);
    float xfm_u32  = fm_clampf((tw - 0.28f) * 1.9f, 0.0f, 1.0f) * (0.92f * 683565275.0f);
    float fold_m   = fm_clampf((tw - 0.60f) * 2.5f, 0.0f, 1.0f);
    float fold_k   = (1.0f + fold_m * 2.4f) * 1024.0f; /* 0.25 * 4096 */
    int use_self   = (tw > 0.005f);
    int use_xfm    = (xfm_u32 > 1000.0f);
    int prev_zero  = 1;
    int k, i;

    if (n > 24) n = 24;
    if (s->note_f != s->last_note_f) {
        s->last_note_f = s->note_f;
        s->f0_cache = 440.0f * fm_exp2f((s->note_f - 69.0f) * (1.0f / 12.0f));
    }
    f0 = s->f0_cache;
    if (s->spec_dirty) {
        riftia_eval_spectrum(s->k[0], s->k[1], s->k[2], det, s->bumps, s->spec_ratio, s->spec_amp);
        s->spec_dirty = 0u;
    }

    for (k = 0; k < RIFTIA_N; k++) {
        float dp = s->drift_ph[k] + drift_speed * (0.75f + 0.13f * (float)k);
        float tri, freq, a = s->spec_amp[k];
        if (dp >= 1.0f) dp -= 1.0f;
        s->drift_ph[k] = dp;
        tri = dp < 0.5f ? (dp * 4.0f - 1.0f) : (3.0f - dp * 4.0f);
        freq = f0 * s->spec_ratio[k] * (1.0f + tri * drift_depth * (k == 0 ? 0.15f : 1.0f));
        if (freq >= nyq_hi || a < 0.015f) {
            a = 0.0f;
            freqs[k] = 0.0f;
        } else {
            if (freq > nyq_lo) a *= (nyq_hi - freq) * inv_nyq_span;
            freqs[k] = freq < 8.0f ? 8.0f : freq;
        }
        tgt_amp[k] = a;
        sum_sq += a * a;
    }

    norm = 0.50f * fm_rsqrtf(sum_sq + 0.22f);
    for (i = 0; i < n; i++) out[i] = 0.0f;
    if (use_xfm) {
        for (i = 0; i < n; i++) prev_buf[i] = 0.0f;
    }

    /* Loop-inverted synthesis: each active partial runs all n samples in registers */
    for (k = 0; k < RIFTIA_N; k++) {
        float ta = tgt_amp[k] * norm;
        float ak = s->amp[k];
        if (ta < 0.002f && ak < 0.002f) {
            s->amp[k] = 0.0f;
            s->prev_s[k] = 0.0f;
            if (use_xfm && !prev_zero) {
                for (i = 0; i < n; i++) prev_buf[i] = 0.0f;
                prev_zero = 1;
            }
            continue;
        }
        {
            uint32_t ph = s->ph[k];
            uint32_t inc_k = (uint32_t)(freqs[k] * hz_to_u32);
            float astep = (ta - ak) * inv_n;
            if (!use_self) {
                for (i = 0; i < n; i++) {
                    ph += inc_k;
                    ak += astep;
                    out[i] += lut[ph >> 20] * ak;
                }
                s->prev_s[k] = lut[ph >> 20];
            } else if (!use_xfm) {
                float sv = s->prev_s[k];
                for (i = 0; i < n; i++) {
                    ph += inc_k;
                    sv = lut[(ph + (uint32_t)(int32_t)(self_u32 * sv)) >> 20];
                    ak += astep;
                    out[i] += sv * ak;
                }
                s->prev_s[k] = sv;
            } else {
                float sv = s->prev_s[k];
                for (i = 0; i < n; i++) {
                    ph += inc_k;
                    sv = lut[(ph + (uint32_t)(int32_t)(self_u32 * sv + xfm_u32 * prev_buf[i])) >> 20];
                    prev_buf[i] = sv;
                    ak += astep;
                    out[i] += sv * ak;
                }
                s->prev_s[k] = sv;
                prev_zero = 0;
            }
            s->ph[k] = ph;
            s->amp[k] = ta;
        }
    }

    /* Post ensemble soft wavefold + 1-pole DC blocker + soft clip */
    {
        float dcx = s->dc_x, dcy = s->dc_y;
        for (i = 0; i < n; i++) {
            float sum = out[i];
            if (fold_m > 0.001f) {
                float cl = fm_clampf(sum, -2.0f, 2.0f);
                float folded = lut[(uint32_t)(int32_t)(cl * fold_k) & 4095u] * 0.72f;
                sum += (folded - sum) * fold_m;
            }
            {
                float y = sum - dcx + 0.996f * dcy;
                dcx = sum;
                dcy = y;
                if (y > 0.90f) {
                    float d = y - 0.90f;
                    y = 0.90f + (d < 0.30f ? d * (1.0f - d * (5.0f / 3.0f)) : 0.10f);
                } else if (y < -0.90f) {
                    float d = -0.90f - y;
                    y = -0.90f - (d < 0.30f ? d * (1.0f - d * (5.0f / 3.0f)) : 0.10f);
                }
                out[i] = y;
            }
        }
        s->dc_x = dcx;
        s->dc_y = dcy;
    }
}
