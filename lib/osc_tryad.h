/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* TRYADS: Coupled triple physical-modeling resonators (Body A <-> Body B <-> Body C) arranged in an
 * asymmetric 3-node feedback triangle with irregular multi-edge topology/drive/filter/ratio curves,
 * continuous 17-stop 3-body cross-material morphing, and staggered 3-phase CdS vactrol-sag cycles.
 *
 * Dual-mode architecture:
 *   - OSC_TRYAD: playable mono voice with physical strike + amplitude-regulated bow/reed sustainer
 *                across all 3 bodies (zero dead zones across COUPLE=0..100%) + KS CYCLE vactrol waves.
 *   - FX_TRYAD:  true stereo 3-body coupled resonator (Body A -> L, Body B -> Center, Body C -> R).
 *
 * Hardware invariants:
 *   - Pure single-precision float, zero double, zero SPI-Flash LUTs in hot loops.
 *   - Zero static mutable state (100% Core-1 / Core-2 reentrant).
 *   - Shares dryad_step_subblock() & dryad_drive_block() with DRYADS for tiny XIP icache footprint.
 *   - sizeof(tryad_t) ~ 12.7 KiB (fits comfortably inside voice_t.plaits_storage [18 KiB] AND fx_slot_t.mem [96 KiB]). */
#pragma once
#include <stdint.h>
#include "osc_dryad.h"

/* 17-stop continuous 3-body cross-material path (0=WOOD, 1=SKIN, 2=METAL, 3=REED, 4=TWIN-T).
 * Covers ALL 5 pure triads + 12 irregular 2- and 3-material combinations; strictly ONE body changes per step:
 *  0:WOOD   1:W-S-W  2:W-S-M  3:S-S-M  4:SKIN   5:S-M-S  6:S-M-R  7:M-M-R  8:METAL
 *  9:M-R-M 10:M-R-T 11:R-R-T 12:REED  13:T-R-R 14:T-W-R 15:T-W-T 16:TWIN-T */
static const uint8_t TRYAD_TRIP_A[17] = { 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 4, 4, 4, 4 };
static const uint8_t TRYAD_TRIP_B[17] = { 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 0, 0, 4 };
static const uint8_t TRYAD_TRIP_C[17] = { 0, 0, 2, 2, 1, 1, 3, 3, 2, 2, 4, 4, 3, 3, 3, 4, 4 };

static inline void tryad_morph_weights(float m01, float w[3][5])
{
    float p = fm_clampf(m01, 0.0f, 1.0f) * 16.0f;
    int idx = (int)p;
    float f;
    int b, i;
    if (idx < 0) idx = 0;
    if (idx > 15) idx = 15;
    f = p - (float)idx;
    for (b = 0; b < 3; b++)
        for (i = 0; i < 5; i++) w[b][i] = 0.0f;
    w[0][TRYAD_TRIP_A[idx]]     += 1.0f - f;
    w[0][TRYAD_TRIP_A[idx + 1]] += f;
    w[1][TRYAD_TRIP_B[idx]]     += 1.0f - f;
    w[1][TRYAD_TRIP_B[idx + 1]] += f;
    w[2][TRYAD_TRIP_C[idx]]     += 1.0f - f;
    w[2][TRYAD_TRIP_C[idx + 1]] += f;
}

/* Irregular 11-stop 3-body pitch triad table (Body A = 0 st, Body B = stB, Body C = stC) */
static const float TRYAD_RATIO_STB[11] = {
    -12.0f,  0.18f,  3.0f,  5.0f,  6.0f,  7.0f,  3.86f, -7.0f,  6.02f,  9.30f, 12.0f
};
static const float TRYAD_RATIO_STC[11] = {
      7.0f, -0.14f,  7.0f, 12.0f, 11.0f, 14.0f,  9.69f, 13.0f, 14.64f, 19.80f, 24.0f
};

static inline void tryad_ratio_st(float k_ratio, float *stB, float *stC)
{
    float p = fm_clampf(k_ratio, 0.0f, 1.0f) * 10.0f;
    int idx = (int)p;
    float f;
    if (idx < 0) idx = 0;
    if (idx > 9) idx = 9;
    f = p - (float)idx;
    *stB = TRYAD_RATIO_STB[idx] + f * (TRYAD_RATIO_STB[idx + 1] - TRYAD_RATIO_STB[idx]);
    *stC = TRYAD_RATIO_STC[idx] + f * (TRYAD_RATIO_STC[idx + 1] - TRYAD_RATIO_STC[idx]);
}

typedef struct {
    /* Hot per-body state at offset 0 for single-instruction PI32V2 addressing */
    dryad_body_t b[3];

    /* Nonlinear dynamics: staggered 3-phase 2-pole CdS vactrol governors */
    float sag1[3], sag2[3];
    float sag_lfo;
    float exc_env, exc_atk, exc_lp;
    float retrig_duck;

    /* Smoothed per-body & per-edge targets + per-sub-block linear ramps */
    float sm_len[3], sm_g[3], sm_ce[3];
    float cur_len[3], cur_g[3], cur_c_bg[3];
    float sm_rev, sm_morph, sm_drive, sm_filter;

    /* Parameters (0..1) */
    float k_couple;
    float k_drive;
    float k_ratio;
    float k_filter;
    float k_cycle;
    float k_morph;

    float note;
    float vel;
    uint32_t rng;
    uint8_t excited;
    uint8_t snap_pitch;

    /* Large waveguide delay lines at the END (12 KiB) so hot scalars stay within small immediate offsets */
    float d[3][DRYAD_DLEN];
} tryad_t;

#if defined(OSC_DRYAD_EXTERN) && !defined(OSC_DRYAD_IMPL)
void tryad_init(tryad_t *t, uint32_t seed);
void tryad_set_params(tryad_t *t, float couple, float drive, float ratio,
                      float filter, float cycle, float morph);
#else
DRYAD_SHARED_ATTR DRYAD_MINSIZE void tryad_init(tryad_t *t, uint32_t seed)
{
    int b;
    __builtin_memset(t, 0, sizeof(*t));
    for (b = 0; b < 3; b++)
        t->sm_ce[b] = t->cur_c_bg[b] = 0.25f;
    t->sm_len[0] = t->cur_len[0] = 168.0f;
    t->sm_len[1] = t->cur_len[1] = 112.0f;
    t->sm_len[2] = t->cur_len[2] = 75.0f;
    t->sm_g[0]   = t->cur_g[0]   = 0.018f;
    t->sm_g[1]   = t->cur_g[1]   = 0.028f;
    t->sm_g[2]   = t->cur_g[2]   = 0.042f;
    t->sm_rev = 0.2f;
    t->sm_drive = t->k_drive = 0.30f;
    t->sm_filter = t->k_filter = 0.50f;
    t->k_couple = 0.45f;
    t->k_ratio = 0.50f;
    t->k_cycle = 0.20f;
    t->note = 60.0f;
    t->vel = 1.0f;
    t->rng = seed ? seed : 0x54525941u;
    t->snap_pitch = 1u;
}

DRYAD_SHARED_ATTR DRYAD_MINSIZE void tryad_set_params(tryad_t *t, float couple, float drive, float ratio,
                                                      float filter, float cycle, float morph)
{
    t->k_couple = fm_clampf(couple, 0.0f, 1.0f);
    t->k_drive  = fm_clampf(drive,  0.0f, 1.0f);
    t->k_ratio  = fm_clampf(ratio,  0.0f, 1.0f);
    t->k_filter = fm_clampf(filter, 0.0f, 1.0f);
    t->k_cycle  = fm_clampf(cycle,  0.0f, 1.0f);
    t->k_morph  = fm_clampf(morph,  0.0f, 1.0f);
}
#endif

static inline void tryad_set_note(tryad_t *t, float midi_note)
{
    t->note = fm_clampf(midi_note, 24.0f, 108.0f);
}

static inline void tryad_trigger(tryad_t *t, float midi_note, float vel)
{
    t->note = fm_clampf(midi_note, 24.0f, 108.0f);
    t->vel = fm_clampf(vel, 0.05f, 1.0f);
    t->exc_env = 1.0f;
    t->exc_atk = 0.0f;
    if (!t->excited || (t->b[0].env + t->b[1].env + t->b[2].env < 0.002f)) {
        t->snap_pitch = 1u;
    } else {
        t->retrig_duck = 1.0f;
    }
    t->excited = 1u;
}

/* Irregular 6-knot asymmetric 3-edge coupling topology across K1 COUPLE (0..1) */
static const float TRYAD_C_KNOTS[6][4] = {
    {  0.00f,  0.00f,  0.00f,  0.00f },
    {  0.11f,  0.14f,  0.08f,  0.18f },
    {  0.34f,  0.40f,  0.10f,  0.48f },
    {  0.58f,  0.54f,  0.52f, -0.22f },
    {  0.78f,  0.76f, -0.72f,  0.38f },
    {  1.15f,  1.08f,  1.18f,  0.65f }
};

/* Irregular 5-knot per-edge drive profile across K2 DRIVE (0..1) */
static const float TRYAD_D_KNOTS[5][4] = {
    { 0.00f, 0.00f, 0.00f, 0.00f },
    { 0.24f, 0.58f, 0.12f, 0.26f },
    { 0.68f, 0.34f, 0.84f, 0.54f },
    { 1.00f, 0.88f, 0.56f, 0.78f },
    { 1.00f, 1.00f, 1.00f, 1.00f }
};

/* Irregular 5-knot 3-edge spectral tilt prism across K4 FILTER (0..1) */
static const float TRYAD_F_KNOTS[5][3] = {
    { 0.06f, 0.14f, 0.08f },
    { 0.84f, 0.14f, 0.48f },
    { 0.50f, 0.52f, 0.48f },
    { 0.78f, 0.88f, 0.22f },
    { 0.98f, 0.94f, 1.00f }
};

#if defined(OSC_DRYAD_EXTERN) && !defined(OSC_DRYAD_IMPL)
void tryad_render_core(tryad_t *t, const float *in_l, const float *in_r,
                       float *out_l, float *out_r, uint32_t n, float sr, int is_fx);
#else
DRYAD_SHARED_ATTR DRYAD_MINSIZE void tryad_render_core(tryad_t *t, const float *in_l, const float *in_r,
                                         float *out_l, float *out_r, uint32_t n, float sr, int is_fx)
{
    float inv_sr = sr > 1.0f ? (1.0f / sr) : (1.0f / 44100.0f);
    float w[3][5], f[3], c_vals[4], d_vals[4], f_vals[3], b_gain[3];
    dryad_bpar_t bpar[3];
    dryad_setup_t s;
    float stB, stC;
    int b;

    if (t->snap_pitch) {
        t->sm_morph  = t->k_morph;
        t->sm_drive  = t->k_drive;
        t->sm_filter = t->k_filter;
    } else {
        float a_p = fm_clampf(0.010f * (float)(n > 32u ? 32u : n), 0.01f, 0.30f);
        t->sm_morph  += a_p * (t->k_morph  - t->sm_morph);
        t->sm_drive  += a_p * (t->k_drive  - t->sm_drive);
        t->sm_filter += a_p * (t->k_filter - t->sm_filter);
    }

    tryad_morph_weights(t->sm_morph, w);
    s.m_skin  = 0.0f;
    s.m_metal = (w[0][2] + w[1][2] + w[2][2]) * (1.0f / 3.0f);
    s.m_reed  = (w[0][3] + w[1][3] + w[2][3]) * (1.0f / 3.0f);
    s.m_twint = (w[0][4] + w[1][4] + w[2][4]) * (1.0f / 3.0f);

    tryad_ratio_st(t->k_ratio, &stB, &stC);
    f[0] = 440.0f * fm_exp2f((t->note - 69.0f) * (1.0f / 12.0f));
    f[1] = f[0] * fm_exp2f(stB * (1.0f / 12.0f));
    f[2] = f[0] * fm_exp2f(stC * (1.0f / 12.0f));

    dryad_knot_lerp(&TRYAD_C_KNOTS[0][0], 4, 6, t->k_couple, c_vals);
    dryad_knot_lerp(&TRYAD_D_KNOTS[0][0], 4, 5, t->sm_drive, d_vals);
    dryad_knot_lerp(&TRYAD_F_KNOTS[0][0], 3, 5, t->sm_filter, f_vals);

    for (b = 0; b < 3; b++) {
        float d = d_vals[b], d2 = d * d;
        float sgn = (b == 1) ? -1.0f : 1.0f;
        float bb = 0.36f * d;
        b_gain[b]      = 1.0f + 2.2f * d + 4.8f * d2;
        bpar[b].b_bias = sgn * bb;
        bpar[b].b_dc   = sgn * dryad_tanh(bb);
        bpar[b].b_norm = 1.0f / (1.0f + 0.55f * d);
        bpar[b].b_fold = (0.26f + 0.40f * s.m_metal + 0.25f * s.m_twint) * d2;
        dryad_filter_coeffs(f_vals[b], inv_sr, &bpar[b].f_lp_c, &bpar[b].f_hp_c);
    }

    s.bodies = t->b; s.d_buf = t->d; s.bpar = bpar;
    s.sm_len = t->sm_len; s.sm_g = t->sm_g; s.sm_c = t->sm_ce;
    s.cur_len = t->cur_len; s.cur_g = t->cur_g; s.cur_c_bg = t->cur_c_bg;
    s.sag1 = t->sag1; s.sag2 = t->sag2; s.sm_rev = &t->sm_rev;
    s.sag_lfo = &t->sag_lfo; s.retrig_duck = &t->retrig_duck;
    s.exc_env = &t->exc_env; s.exc_atk = &t->exc_atk; s.exc_lp = &t->exc_lp;
    s.snap_pitch = &t->snap_pitch; s.rng = &t->rng;
    s.w = w; s.freq = f; s.c_tgt = c_vals; s.b_gain = b_gain;
    s.sr = sr; s.inv_sr = inv_sr; s.kc = t->k_couple; s.post_drv = d_vals[3];
    s.cyc = t->k_cycle; s.vel = t->vel; s.rev_tgt = c_vals[3];
    s.nb = 3; s.is_fx = is_fx; s.excited = t->excited;
    dryad_finish_and_run(&s, in_l, in_r, out_l, out_r, n);
}
#endif

static inline void tryad_render_osc(tryad_t *t, float *out, uint32_t n, float sr)
{
    tryad_render_core(t, 0, 0, out, 0, n, sr, 0);
}

static inline void tryad_render_fx(tryad_t *t, const float *in_l, const float *in_r,
                                   float *out_l, float *out_r, uint32_t n, float sr)
{
    tryad_render_core(t, in_l, in_r, out_l, out_r, n, sr, 1);
}
