/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* SWARMZ: 8-voice morphing Saw -> Supersaw -> Additive swarm oscillator with Riftia tuning worlds
 * and continuous inter-swarm modulation (Chain FM -> Ring Mod -> Feedback Chaos).
 * Reuses RIFTIA_RATIOS[18][16] and rings::lut_sine[4096] (0 B extra table Flash).
 * Fits completely inside voice_t.plaits_storage (0 B extra SRAM).
 * Strict single-precision float only (FM-1 FPU invariant). */
#pragma once
#include <stdint.h>
#include "fastmath.h"
#include "rings_dsp.h"
#include "osc_riftia.h"

#define SWARMZ_N 8

static const uint8_t SWARMZ_RIDX[SWARMZ_N] = { 0, 1, 2, 3, 5, 6, 8, 11 };
static const int8_t  SWARMZ_DET[SWARMZ_N]  = { 0, -22, 24, -56, 58, -96, 100, -14 };

typedef struct {
    uint32_t ph[SWARMZ_N];
    float amp[SWARMZ_N];
    float drift_ph[SWARMZ_N];
    float ratios[SWARMZ_N];
    float weights[SWARMZ_N];
    float last_fb, f0;
    float k[4];    /* 0=SHAPE, 1=SPREAD, 2=TUNING, 3=XMOD */
    float tilt, mod;
    /* Precomputed block constants (updated in SWARMZ_MINSIZE eval_params) */
    float saw_mix, add_mix, fm_u32, fb_u32, rm_amt, chaos_amt, drift_d, drift_s;
    float dc_x, dc_y;
    uint8_t dirty;
} osc_swarmz_t;

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define SWARMZ_MINSIZE __attribute__((minsize, noinline))
#endif
#endif
#ifndef SWARMZ_MINSIZE
#define SWARMZ_MINSIZE
#endif

static SWARMZ_MINSIZE void swarmz_eval_params(osc_swarmz_t *s)
{
    float shape = s->k[0], spread = s->k[1], xmod = s->k[3], tilt = s->tilt, mod = s->mod;
    float ft = s->k[2] * (float)(RIFTIA_N_TUNINGS - 1);
    int i0 = (int)ft, k;
    float tf, sup, int_sp, det_sp, side_fade, fm_a, sum_sq = 0.0f;

    if (i0 >= RIFTIA_N_TUNINGS - 1) { i0 = RIFTIA_N_TUNINGS - 2; tf = 1.0f; }
    else { tf = ft - (float)i0; }

    s->add_mix = fm_clampf((shape - 0.5f) * 2.0f, 0.0f, 1.0f);
    s->saw_mix = 1.0f - s->add_mix;
    fm_a = xmod * (1.0f - fm_clampf((mod - 0.45f) * 1.1f, 0.0f, 0.45f));
    s->rm_amt = xmod * fm_clampf((mod - 0.25f) * 2.0f, 0.0f, 1.0f);
    s->chaos_amt = xmod * fm_clampf((mod - 0.65f) * 2.857f, 0.0f, 1.0f);
    s->fm_u32 = fm_a * fm_a * (1.65f * 683565275.0f);
    s->fb_u32 = (s->chaos_amt * 1.25f + (spread < 0.02f ? xmod * 0.85f : 0.0f)) * 683565275.0f;
    s->drift_d = spread * spread * 0.009f;
    s->drift_s = (0.14f + spread * 1.10f) * (24.0f / 44100.0f);

    sup = 1.0f - fm_fabsf(shape * 2.0f - 1.0f);
    int_sp = spread * (1.0f - sup * 0.65f * (1.0f - spread));
    det_sp = spread * (0.28f + 0.72f * spread) * (0.012f + 0.058f * sup);
    side_fade = fm_clampf(spread * 12.5f, 0.0f, 1.0f);

    for (k = 0; k < SWARMZ_N; k++) {
        uint8_t ri = SWARMZ_RIDX[k];
        float r0 = (float)RIFTIA_RATIOS[i0][ri] * (1.0f / 256.0f);
        float r1 = (float)RIFTIA_RATIOS[i0 + 1][ri] * (1.0f / 256.0f);
        float w;
        if (k == 0) {
            s->ratios[0] = 1.0f;
            w = fm_clampf(1.12f - tilt * 0.62f, 0.35f, 1.0f);
        } else {
            float tr = r0 + (r1 - r0) * tf;
            float u = (float)k * (1.0f / 7.0f);
            s->ratios[k] = (1.0f + (tr - 1.0f) * int_sp) * (1.0f + (float)SWARMZ_DET[k] * 0.01f * det_sp);
            w = side_fade * ((1.0f - 0.72f * u) + ((0.22f + 0.92f * u) - (1.0f - 0.72f * u)) * tilt);
        }
        s->weights[k] = w;
        sum_sq += w * w;
    }
    {
        float norm = 0.56f * fm_rsqrtf(sum_sq + 0.20f);
        for (k = 0; k < SWARMZ_N; k++) s->weights[k] *= norm;
    }
}

static SWARMZ_MINSIZE void osc_swarmz_init(osc_swarmz_t *s)
{
    int k;
    for (k = 0; k < SWARMZ_N; k++) {
        s->ph[k] = (uint32_t)(k * 2654435761u);
        s->amp[k] = 0.0f;
        s->drift_ph[k] = (float)k * 0.1318034f;
    }
    s->last_fb = 0.0f;
    s->f0 = 261.6256f;
    s->k[0] = 0.35f; s->k[1] = 0.45f; s->k[2] = 0.0f; s->k[3] = 0.20f;
    s->tilt = 0.50f; s->mod = 0.25f;
    s->dc_x = 0.0f; s->dc_y = 0.0f;
    s->dirty = 1u;
}

/* Pure-register -60 dB parabolic sine on 32-bit unsigned phase (ZERO Flash LUT reads, ZERO XIP cache thrashing!) */
static inline __attribute__((always_inline)) float swarmz_sin32(uint32_t p)
{
    float x = (float)(int32_t)p * (1.0f / 2147483648.0f);
    float y = 4.0f * x * (1.0f - fm_fabsf(x));
    return y * (0.775f + 0.225f * fm_fabsf(y));
}

#ifdef PLAT_RAM_CODE
#define SWARMZ_RAM_CODE PLAT_RAM_CODE
#else
#define SWARMZ_RAM_CODE
#endif

static SWARMZ_MINSIZE void osc_swarmz_set_params(osc_swarmz_t *s, float k0, float k1, float k2, float k3,
                                                 float tilt, float mod)
{
    float nk0 = fm_clampf(k0, 0.0f, 1.0f);
    float nk1 = fm_clampf(k1, 0.0f, 1.0f);
    float nk2 = fm_clampf(k2, 0.0f, 1.0f);
    float nk3 = fm_clampf(k3, 0.0f, 1.0f);
    float nt  = fm_clampf(tilt, 0.0f, 1.0f);
    float nm  = fm_clampf(mod, 0.0f, 1.0f);
    if (nk0 != s->k[0] || nk1 != s->k[1] || nk2 != s->k[2] || nk3 != s->k[3] ||
        nt != s->tilt || nm != s->mod) {
        s->k[0] = nk0; s->k[1] = nk1; s->k[2] = nk2; s->k[3] = nk3;
        s->tilt = nt; s->mod = nm;
        s->dirty = 1u;
    }
}

static SWARMZ_MINSIZE void osc_swarmz_set_note(osc_swarmz_t *s, float note_f)
{
    s->f0 = 440.0f * fm_exp2f((fm_clampf(note_f, 12.0f, 116.0f) - 69.0f) * (1.0f / 12.0f));
}

static inline void osc_swarmz_note_on(osc_swarmz_t *s, float note_f)
{
    osc_swarmz_set_note(s, note_f);
    s->last_fb = 0.0f;
}

/* Hot per-block DSP render in zero-wait-state SRAM (.app_ram): 64-sample chunks, pure-register sine, ZERO Flash reads! */
static SWARMZ_RAM_CODE __attribute__((noinline)) void osc_swarmz_render_ram(osc_swarmz_t *__restrict s, float *__restrict out, int n, float sr)
{
    float prev_buf[64];
    float inv_sr = 1.0f / (sr > 1.0f ? sr : 44100.0f);
    float hz_to_u32 = 4294967296.0f * inv_sr;
    float nyq_lo = 0.36f * sr, nyq_hi = 0.45f * sr;
    float inv_nyq = 1.0f / (nyq_hi - nyq_lo);
    float inv_n = 1.0f / (float)(n > 0 ? n : 1);
    float f0 = s->f0;
    float saw_mix = s->saw_mix, add_mix = s->add_mix;
    float rm_amt = s->rm_amt, chaos_amt = s->chaos_amt;
    float drift_step_scale = (float)n * (1.0f / 24.0f);
    int k, i;

    if (n > 64) n = 64;
    for (i = 0; i < n; i++) { out[i] = 0.0f; prev_buf[i] = s->last_fb; }

    for (k = 0; k < SWARMZ_N; k++) {
        float dp = s->drift_ph[k] + s->drift_s * drift_step_scale * (0.71f + 0.17f * (float)k);
        float tri, freq, ta = s->weights[k], ak = s->amp[k];
        if (dp >= 1.0f) dp -= 1.0f;
        s->drift_ph[k] = dp;
        tri = dp < 0.5f ? (dp * 4.0f - 1.0f) : (3.0f - dp * 4.0f);
        freq = f0 * s->ratios[k] * (1.0f + tri * s->drift_d * (k ? 1.0f : 0.1f));
        if (freq >= nyq_hi) ta = 0.0f;
        else if (freq > nyq_lo) ta *= (nyq_hi - freq) * inv_nyq;
        if (ta < 0.002f && ak < 0.002f) { s->amp[k] = 0.0f; continue; }
        if (freq < 8.0f) freq = 8.0f;

        {
            uint32_t ph = s->ph[k], inc = (uint32_t)(freq * hz_to_u32);
            float dt = freq * inv_sr, inv_dt = 1.0f / (dt > 1e-5f ? dt : 1e-5f);
            float da = (ta - ak) * inv_n;
            float pm_g = k ? s->fm_u32 : s->fb_u32;
            float rm_g = k ? rm_amt : 0.0f;
            float lv = s->last_fb;

            for (i = 0; i < n; i++) {
                uint32_t mph = ph + (uint32_t)(int32_t)(prev_buf[i] * pm_g);
                float v = 0.0f;
                if (saw_mix > 0.005f) {
                    float pf = (float)mph * (1.0f / 4294967296.0f);
                    float sv = 2.0f * pf - 1.0f;
                    if (pf < dt) { float u = pf * inv_dt; sv -= u + u - u * u - 1.0f; }
                    else if (pf > 1.0f - dt) { float u = (pf - 1.0f) * inv_dt; sv -= u * u + u + u + 1.0f; }
                    v = sv * saw_mix;
                }
                if (add_mix > 0.005f) v += swarmz_sin32(mph) * add_mix;
                if (rm_g > 0.005f) v += (v * prev_buf[i] * 1.45f - v) * rm_g;
                prev_buf[i] = lv = v;
                ak += da;
                out[i] += v * ak;
                ph += inc;
            }
            s->ph[k] = ph;
            s->amp[k] = ta;
            if (k == SWARMZ_N - 1 || (k == 0 && s->k[1] < 0.02f))
                s->last_fb = lv / (1.0f + 0.5f * fm_fabsf(lv));
        }
    }

    {
        float dc_x = s->dc_x, dc_y = s->dc_y;
        float fold_k = (1.0f + chaos_amt * 2.5f) * 1024.0f;
        for (i = 0; i < n; i++) {
            float x = out[i], y;
            if (chaos_amt > 0.01f)
                x += (swarmz_sin32((uint32_t)(int32_t)(x * fold_k) << 20) * 0.72f - x) * chaos_amt;
            y = x - dc_x + 0.995f * dc_y;
            dc_x = x; dc_y = y;
            out[i] = y;
        }
        s->dc_x = dc_x; s->dc_y = dc_y;
    }
}

static inline void osc_swarmz_render(osc_swarmz_t *__restrict s, float *__restrict out, int n, float sr)
{
    if (s->dirty) { swarmz_eval_params(s); s->dirty = 0u; }
#ifdef PLAT_FAR
    PLAT_FAR(osc_swarmz_render_ram)(s, out, n, sr);
#else
    osc_swarmz_render_ram(s, out, n, sr);
#endif
}
