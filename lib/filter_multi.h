/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* Multi-mode voice filter for Crescent's EDIT screen:
 *   FILTER_LP12  - 12 dB/oct TPT Cytomic state-variable low-pass (identical to lib/filter_lp12.h)
 *   FILTER_LP24  - 24 dB/oct 4-pole zero-delay-feedback ladder low-pass with passband compensation
 *   FILTER_BP12  - 12 dB/oct constant-peak bandpass (resonance sets Q / bandwidth; works with pre-filter drive)
 *   FILTER_HP12  - 12 dB/oct resonant high-pass
 *   FILTER_NOTCH - 12 dB/oct resonant notch (band-reject)
 *   FILTER_COMB  - feedback comb filter (512-sample 16-bit delay line = 1 KiB/voice, 87 Hz .. 18 kHz; the line
 *                  is the caller's, given to filter_multi_init: 1024 samples x 4 filters overran the FM-1's SRAM)
 *
 * Pure freestanding C99 + include/fastmath.h, no dynamic allocation, no lookup tables. */
#pragma once
#include <stdint.h>
#include "fastmath.h"

enum {
    FILTER_LP12,
    FILTER_LP24,
    FILTER_BP12,
    FILTER_HP12,
    FILTER_NOTCH,
    FILTER_COMB,
    N_FILTER
};

#define FILTER_COMB_LEN  512u
#define FILTER_COMB_MASK (FILTER_COMB_LEN - 1u)
#define FILTER_COMB_LP_ALPHA 0.75f

typedef struct {
    uint8_t type;
    /* Cytomic TPT SVF state (LP12, BP12, HP12, NOTCH) */
    float g, k, a1, a2, a3, svf_in_gain, notch_c;
    float ic1eq, ic2eq;
    /* ZDF 4-pole ladder state (LP24) */
    float lad_G, lad_h, lad_G2, lad_G3, lad_k, lad_comp, lad_inv_den;
    float s1, s2, s3, s4;
    /* Feedback comb state (COMB): the delay line is the caller's (FILTER_COMB_LEN int16_t, 1 KiB a voice); none
     * (NULL): COMB passes its input through (the EDIT screen's previews, which draw COMB analytically) */
    float comb_delay, comb_fb, comb_out_gain;
    float comb_lp;
    uint16_t comb_write;
    int16_t *comb_buf;
    uint32_t noise_state; /* subtle thermal noise floor (-96 dBFS) to ignite self-oscillation instantaneously */
    float last_cutoff, last_reso; /* coefficient cache: avoids 32x/block fm_tanf + fdiv when cutoff/reso are steady */
} filter_multi_t;

static inline float filter_fast_tanh(float x)
{
    if (fm_fabsf(x) < 1.5f)
        return x * (1.0f - (4.0f / 27.0f) * x * x);
    return x < 0.0f ? -1.0f : 1.0f;
}

static inline void filter_multi_reset(filter_multi_t *f)
{
    uint32_t i;
    f->ic1eq = f->ic2eq = 0.0f;
    f->s1 = f->s2 = f->s3 = f->s4 = 0.0f;
    f->comb_lp = 0.0f;
    f->comb_write = 0;
    if (f->comb_buf)
        for (i = 0; i < FILTER_COMB_LEN; i++)
            f->comb_buf[i] = 0;
}

static inline void filter_multi_init(filter_multi_t *f, int16_t *comb_buf)
{
    f->comb_buf = comb_buf;
    f->type = FILTER_LP12;
    f->g = f->k = f->a1 = f->a2 = f->a3 = 0.0f;
    f->svf_in_gain = 1.0f;
    f->notch_c = -1.0f;
    f->lad_G = f->lad_G2 = f->lad_G3 = f->lad_k = 0.0f;
    f->lad_h = 1.0f;
    f->lad_comp = 1.0f;
    f->lad_inv_den = 1.0f;
    f->comb_delay = 100.0f;
    f->comb_fb = 0.0f;
    f->comb_out_gain = 1.0f;
    f->noise_state = 0x51A7BEEFu;
    f->last_cutoff = -1.0f;
    f->last_reso = -10.0f;
    filter_multi_reset(f);
}

static inline void filter_multi_set_type(filter_multi_t *f, uint8_t type)
{
    if (type >= N_FILTER) type = FILTER_LP12;
    if (f->type != type) {
        f->type = type;
        f->last_cutoff = -1.0f;
        filter_multi_reset(f);
    }
}

/* Recomputes coefficients for the active filter type only (cheap per-sample under cutoff/env/LFO modulation). */
static inline void filter_multi_set(filter_multi_t *f, uint8_t type, float cutoff_hz, float resonance, float sample_rate)
{
    float nyquist_guard = sample_rate * 0.49f;
    if (type >= N_FILTER) type = FILTER_LP12;
    if (f->type != type) {
        f->type = type;
        f->last_cutoff = -1.0f;
        filter_multi_reset(f);
    }
    if (cutoff_hz < 5.0f) cutoff_hz = 5.0f;
    if (cutoff_hz > nyquist_guard) cutoff_hz = nyquist_guard;
    if (cutoff_hz == f->last_cutoff && resonance == f->last_reso)
        return;
    f->last_cutoff = cutoff_hz;
    f->last_reso = resonance;

    if (type == FILTER_COMB) {
        float r = fm_clampf(resonance, -1.0f, 1.0f);
        float abs_r = fm_fabsf(r);
        float inv = 1.0f - abs_r;
        float fb_mag = (1.0f - inv * inv) * 0.995f;    /* 0 .. 0.995: self-sustaining screaming comb at +/-100% */
        float d = sample_rate / cutoff_hz;
        if (d < 2.0f) d = 2.0f;
        if (d > (float)(FILTER_COMB_LEN - 2u)) d = (float)(FILTER_COMB_LEN - 2u);
        f->comb_delay = d;
        f->comb_fb = r < 0.0f ? -fb_mag : fb_mag;       /* negative feedback = hollow odd-harmonic comb */
        f->comb_out_gain = 1.0f - 0.55f * fb_mag;       /* keeps resonant peaks in a musical loudness range */
        return;
    }

    if (type == FILTER_LP24) {
        float resonance01 = fm_clampf(resonance, 0.0f, 1.0f);
        float g = fm_tanf(FM_PI * cutoff_hz / sample_rate);
        float G = g / (1.0f + g);
        float G2 = G * G;
        float G4 = G2 * G2;
        float kc, taper;
        f->lad_G = G;
        f->lad_h = 1.0f - G;
        f->lad_G2 = G2;
        f->lad_G3 = G2 * G;
        f->lad_k = resonance01 * 4.75f;                /* 0 .. 4.75: crosses 4.0 self-oscillation at ~84% RES */
        kc = f->lad_k < 3.0f ? f->lad_k : 3.0f;
        /* Taper bass compensation gently above 65% RES so loud driven bass never starves ladder feedback */
        taper = resonance01 > 0.65f ? (1.0f - 0.55f * (resonance01 - 0.65f) * (1.0f / 0.35f)) : 1.0f;
        f->lad_comp = 1.0f + kc * 0.40f * taper;
        f->lad_inv_den = 1.0f / (1.0f + f->lad_k * G4);
        return;
    }

    /* Analogue nonlinear TPT Cytomic SVF (LP12, BP12, HP12, NOTCH):
     * damping k = 2*(1-r)^2 - 0.24*r^4 crosses zero around 79% RES into fierce MS-20/OTA self-oscillation.
     * For FILTER_NOTCH, negative resonance (-1..0) inverts the notch into a resonant formant peak with the
     * same bounded pole trajectory and OTA soft saturation. */
    {
        float r_signed = (type == FILTER_NOTCH) ? fm_clampf(resonance, -1.0f, 1.0f) : fm_clampf(resonance, 0.0f, 1.0f);
        float r = fm_fabsf(r_signed);
        float u = 1.0f - r;
        float r2 = r * r;
        f->g = fm_tanf(FM_PI * cutoff_hz / sample_rate);
        f->k = 2.0f * u * u - 0.24f * (r2 * r2);
        f->svf_in_gain = r > 0.60f ? (1.0f - 0.35f * (r - 0.60f) * (1.0f / 0.40f)) : 1.0f;
        if (type == FILTER_NOTCH && r_signed < 0.0f) {
            float ramp = r < 0.15f ? (r * (1.0f / 0.15f)) : 1.0f;
            float pk = f->k > 0.36f ? f->k : 0.36f;
            f->notch_c = ramp * pk;                    /* positive BP addition -> inverted resonant peak */
        } else {
            f->notch_c = -1.0f;                        /* sentinel: standard notch (in - nk * v1) */
        }
        f->a1 = 1.0f / (1.0f + f->g * (f->g + f->k));
        f->a2 = f->g * f->a1;
        f->a3 = f->g * f->a2;
    }
}

static inline float filter_sat_3(float t)
{
    if (fm_fabsf(t) < 4.5f)
        return t * (1.0f - (4.0f / 243.0f) * t * t);
    return t < 0.0f ? -3.0f : 3.0f;
}

static inline float filter_sat_26(float t)
{
    if (fm_fabsf(t) < 3.9f)
        return t * (1.0f - (4.0f / (27.0f * 2.6f * 2.6f)) * t * t);
    return t < 0.0f ? -2.6f : 2.6f;
}

/* Block-wise filter processing: dispatches f->type once per block and keeps filter states in local registers
 * across all n samples (8x fewer calls & branches when driven by voice.c's 8-sample sub-block loop). */
static inline void filter_multi_process_block(filter_multi_t *__restrict f, float *__restrict buf, uint32_t n)
{
    uint32_t i;
    uint8_t type = f->type;
    if (type == FILTER_COMB) {
        int16_t *__restrict cbuf = f->comb_buf;
        float delay = f->comb_delay, fb = f->comb_fb, og = f->comb_out_gain, lp = f->comb_lp;
        uint16_t wr = f->comb_write;
        if (!cbuf) return;
        for (i = 0u; i < n; i++) {
            float rpos = (float)wr - delay;
            uint16_t i0, i1;
            float frac, d0, d1, delayed, y, stored;
            int32_t q15;
            if (rpos < 0.0f) rpos += (float)FILTER_COMB_LEN;
            i0 = (uint16_t)rpos & FILTER_COMB_MASK;
            i1 = (uint16_t)((i0 + 1u) & FILTER_COMB_MASK);
            frac = rpos - (float)(int32_t)rpos;
            d0 = (float)cbuf[i0] * (1.0f / 16384.0f);
            d1 = (float)cbuf[i1] * (1.0f / 16384.0f);
            delayed = d0 + (d1 - d0) * frac;
            lp += FILTER_COMB_LP_ALPHA * (delayed - lp);
            y = buf[i] + fb * lp;
            stored = 2.0f * filter_fast_tanh(y * 0.5f);
            q15 = (int32_t)(stored * 16384.0f);
            if (q15 > 32767) q15 = 32767;
            if (q15 < -32768) q15 = -32768;
            cbuf[wr] = (int16_t)q15;
            wr = (uint16_t)((wr + 1u) & FILTER_COMB_MASK);
            buf[i] = stored * og;
        }
        f->comb_lp = fm_flush(lp);
        f->comb_write = wr;
        return;
    }

    if (type == FILTER_LP24) {
        float G = f->lad_G, h = f->lad_h, G2 = f->lad_G2, G3 = f->lad_G3;
        float lk = f->lad_k, comp = f->lad_comp, inv_den = f->lad_inv_den;
        float s1 = f->s1, s2 = f->s2, s3 = f->s3, s4 = f->s4;
        uint32_t ns = f->noise_state;
        int do_noise = (lk > 3.85f);
        for (i = 0u; i < n; i++) {
            float S = h * (G3 * s1 + G2 * s2 + G * s3 + s4);
            float u = (buf[i] * comp - lk * S) * inv_den;
            float v1, y1, v2, y2, v3, y3, v4, y4;
            if (do_noise) {
                ns = ns * 1664525u + 1013904223u;
                u += ((float)((int32_t)(ns >> 16) - 32768) * (1.0f / 32768.0f)) * 2e-5f;
            }
            u = filter_sat_26(u + 0.104f) - 0.103951f;
            v1 = (u - s1) * G;  y1 = v1 + s1; s1 = y1 + v1;
            v2 = (y1 - s2) * G; y2 = v2 + s2; s2 = filter_sat_26(y2 + v2);
            v3 = (y2 - s3) * G; y3 = v3 + s3; s3 = y3 + v3;
            v4 = (y3 - s4) * G; y4 = v4 + s4; s4 = filter_sat_26(y4 + v4);
            buf[i] = y4;
        }
        f->s1 = fm_flush(s1); f->s2 = fm_flush(s2);
        f->s3 = fm_flush(s3); f->s4 = fm_flush(s4);
        f->noise_state = ns;
        return;
    }

    /* Analogue nonlinear Cytomic TPT SVF: LP12, BP12, HP12, NOTCH */
    {
        float g = f->g, k = f->k, a1_b = f->a1, a2 = f->a2, a3 = f->a3;
        float ig = f->svf_in_gain, ic1 = f->ic1eq, ic2 = f->ic2eq;
        float bp_g = k > 0.36f ? k : 0.36f;
        float notch_c = f->notch_c;
        uint32_t ns = f->noise_state;
        int do_noise = (k < 0.01f);
        int low_k = (k < 0.02f);
        for (i = 0u; i < n; i++) {
            float in = buf[i] * ig;
            float bp_sq = ic1 * ic1;
            float dk = 0.07f * bp_sq;
            float k_nl = k + dk;
            float v3, v1, v2;
            if (k_nl > 4.0f) { k_nl = 4.0f; dk = 4.0f - k; }
            if (do_noise) {
                ns = ns * 1664525u + 1013904223u;
                in += ((float)((int32_t)(ns >> 16) - 32768) * (1.0f / 32768.0f)) * 2e-5f;
            }
            v3 = in - ic2;
            if (bp_sq > 0.002f || low_k) {
                float e = a2 * dk;
                float a1 = (e >= -0.15f && e <= 0.15f) ? (a1_b * (1.0f - e + e * e))
                                                      : (1.0f / (1.0f + g * (g + k_nl)));
                v1 = a1 * (ic1 + g * v3);
                v2 = ic2 + g * v1;
            } else {
                v1 = a1_b * ic1 + a2 * v3;
                v2 = ic2 + a2 * ic1 + a3 * v3;
            }
            ic1 = filter_sat_3(2.0f * v1 - ic1);
            ic2 = filter_sat_3(2.0f * v2 - ic2);
            if (type == FILTER_LP12) {
                buf[i] = v2;
            } else if (type == FILTER_BP12) {
                buf[i] = bp_g * v1;
            } else if (type == FILTER_HP12) {
                float hk = k_nl > 0.0f ? k_nl : 0.0f;
                buf[i] = in - hk * v1 - v2;
            } else {
                if (notch_c >= 0.0f) buf[i] = in + notch_c * v1;
                else {
                    float nk = k_nl > 0.0f ? k_nl : 0.0f;
                    buf[i] = in - nk * v1;
                }
            }
        }
        f->ic1eq = fm_flush(ic1);
        f->ic2eq = fm_flush(ic2);
        f->noise_state = ns;
    }
}

static inline float filter_multi_process(filter_multi_t *f, float in)
{
    filter_multi_process_block(f, &in, 1u);
    return in;
}

/* Exact steady-state linear magnitude |H(freq_hz)| for FILTER_COMB (signed resonance -1..+1), used by the EDIT
 * frequency-response visualization so both positive (even+odd) and negative (odd-harmonic) comb teeth render cleanly. */
static inline float filter_multi_comb_mag(float cutoff_hz, float resonance, float freq_hz, float sample_rate)
{
    float abs_r, inv, d, fb_mag, fb, out_gain, w, cw, sw, a, lp_den, lp_re, lp_im, wd, cd, sd, re, im, den;
    if (cutoff_hz < 5.0f) cutoff_hz = 5.0f;
    if (cutoff_hz > sample_rate * 0.49f) cutoff_hz = sample_rate * 0.49f;
    resonance = fm_clampf(resonance, -1.0f, 1.0f);
    abs_r = fm_fabsf(resonance);
    inv = 1.0f - abs_r;
    d = sample_rate / cutoff_hz;
    if (d < 2.0f) d = 2.0f;
    if (d > (float)(FILTER_COMB_LEN - 2u)) d = (float)(FILTER_COMB_LEN - 2u);
    fb_mag = (1.0f - inv * inv) * 0.995f;
    fb = resonance < 0.0f ? -fb_mag : fb_mag;
    out_gain = 1.0f - 0.55f * fb_mag;

    /* 1-pole damping LP: H_lp(e^jw) = a / (1 - (1 - a) * e^-jw) */
    w = FM_TWO_PI * freq_hz / sample_rate;
    cw = fm_cosf(w);
    sw = fm_sinf(w);
    a = FILTER_COMB_LP_ALPHA;
    lp_den = (1.0f - (1.0f - a) * cw) * (1.0f - (1.0f - a) * cw) + ((1.0f - a) * sw) * ((1.0f - a) * sw);
    if (lp_den < 1e-6f) lp_den = 1e-6f;
    lp_re = a * (1.0f - (1.0f - a) * cw) / lp_den;
    lp_im = -a * ((1.0f - a) * sw) / lp_den;

    /* Multiply by e^(-j w d) */
    wd = w * d;
    cd = fm_cosf(wd);
    sd = fm_sinf(wd);
    re = 1.0f - fb * (lp_re * cd + lp_im * sd);
    im = -fb * (lp_im * cd - lp_re * sd);
    den = fm_sqrtf(re * re + im * im);
    if (den < 1e-4f) den = 1e-4f;
    return out_gain / den;
}
