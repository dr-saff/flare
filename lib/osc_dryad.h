/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* DRYADS: Coupled dual physical-modeling resonators (Body A <-> Body B) with strong mutual feedback,
 * multi-stage asymmetric analog saturation & wavefolding, loop tilt filtering, continuous 15-stop
 * cross-material morphing (all 5 pure pairs + all 10 cross-material hybrids), and a continuous
 * acoustic-Larsen <-> 2-pole CdS vactrol-sag autonomous feedback-cycle spectrum.
 *
 * Dual-mode architecture:
 *   - OSC_DRYAD: playable mono voice with physical strike + amplitude-regulated bow/reed sustainer
 *                so every setting from COUPLE=0%..100% sings richly, plus KS CYCLE vactrol cycles.
 *   - FX_DRYAD:  true stereo external-audio-excited coupled resonator (Body A -> L, Body B -> R).
 *
 * Hardware invariants:
 *   - Pure single-precision float, zero double, zero SPI-Flash LUTs in hot loops.
 *   - Zero static mutable state (100% Core-1 / Core-2 reentrant).
 *   - Hot per-body scalar state lives at offset 0 of dryad_t/tryad_t (large delay buffers at the end)
 *     for compact PI32V2 direct-immediate addressing and minimal stack spills.
 *   - sizeof(dryad_t) ~ 8.5 KiB (fits comfortably inside voice_t.plaits_storage AND fx_slot_t.mem). */
#pragma once
#include <stdint.h>
#include "fastmath.h"

#define DRYAD_DLEN 1024u
#define DRYAD_DMASK (DRYAD_DLEN - 1u)

/* 15-stop continuous cross-material path covering ALL 5 pure pairs + ALL 10 cross-material hybrids.
 * Material indices: 0=WOOD, 1=SKIN, 2=METAL, 3=REED, 4=TWIN-T.
 * Exactly ONE resonator changes material at every step (zero abrupt jumps, smooth 1:1 morphs):
 *   0:(W,W)  1:(W,S)  2:(S,S)  3:(S,M)  4:(M,M)  5:(M,R)  6:(R,R)  7:(R,T)
 *   8:(T,T)  9:(W,T) 10:(W,M) 11:(T,M) 12:(T,S) 13:(R,S) 14:(R,W) */
static const uint8_t DRYAD_PAIR_A[15] = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 0, 0, 4, 4, 3, 3 };
static const uint8_t DRYAD_PAIR_B[15] = { 0, 1, 1, 2, 2, 3, 3, 4, 4, 4, 2, 2, 1, 1, 0 };

static inline void dryad_morph_weights(float m01, float wA[5], float wB[5])
{
    float p = fm_clampf(m01, 0.0f, 1.0f) * 14.0f;
    int idx = (int)p;
    float f;
    int i;
    if (idx < 0) idx = 0;
    if (idx > 13) idx = 13;
    f = p - (float)idx;
    for (i = 0; i < 5; i++) { wA[i] = 0.0f; wB[i] = 0.0f; }
    wA[DRYAD_PAIR_A[idx]]     += 1.0f - f;
    wA[DRYAD_PAIR_A[idx + 1]] += f;
    wB[DRYAD_PAIR_B[idx]]     += 1.0f - f;
    wB[DRYAD_PAIR_B[idx + 1]] += f;
}

/* Compact 60-byte per-body hot DSP state (shared by DRYADS & TRYADS, placed at offset 0 of both structs). */
typedef struct {
    uint32_t wr;
    float lp, wg_dc, ap_x, ap_y;
    float sv_ic1, sv_ic2;
    float f_lp, f_hp_x, f_hp_y;
    float dc_x, dc_y;
    float fm_lp, env, prev_y;
} dryad_body_t;

typedef struct {
    /* Hot per-body state at offset 0 for single-instruction PI32V2 addressing */
    dryad_body_t b[2];

    /* Nonlinear dynamics: staggered dual 2-pole CdS vactrol governors, exciter */
    float sag1[2], sag2[2];
    float sag_lfo;
    float exc_env, exc_atk, exc_lp;
    float retrig_duck;

    /* Smoothed targets & per-sub-block linear-interpolation cursors */
    float sm_len[2], sm_g[2], sm_c[2];
    float cur_len[2], cur_g[2], cur_c_bg[2];
    float sm_morph, sm_drive, sm_filter;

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

    /* Large waveguide delay lines placed at the END so all hot scalars stay within small immediate offsets */
    float d[2][DRYAD_DLEN];
} dryad_t;

/* Compact per-body sub-block parameters passed to shared dryad_step_subblock() */
typedef struct {
    float *d_buf;
    float len_cur, d_len, len_fm;
    float g_cur, d_g, g_fm;
    float c_cur, d_c;
    float f_lp_c, f_hp_c;
    float b_bias, b_dc, b_norm, b_fold;
    float body_bias, body_dc, therm;
    float svf_blend, w_reed, lp_eff, disp, ret, def;
    float sv_k, self_g, sv_cg;
    float ext_wg, ext_sv, co_wg;
    float whisp_g, strike_g;
    uint8_t mode; /* 0 = WG only, 1 = SVF only, 2 = hybrid */
    uint8_t fwd_i, rev_i;
} dryad_bpar_t;

typedef struct {
    float body_scale, body_norm;
    float sv_ceil, inv_sv_ceil;
    float exc_decay, exc_lp_c, exc_bump;
    float rev_mix;
    float *exc_env, *exc_atk, *exc_lp;
    float vel;
    uint32_t *rng;
    int is_fx;
} dryad_sub_t;

/* IEEE-754 finite check (0 libm, catches both NaN and +-Inf) */
static inline __attribute__((always_inline)) int dryad_is_finite(float x)
{
    fm_bits_t b;
    b.f = x;
    return ((b.u & 0x7F800000u) != 0x7F800000u);
}

/* Fast 1-branch common-path C1-continuous division-free cubic soft-clipper in [-1, +1] (NaN-safe, 0 fdiv). */
static inline __attribute__((always_inline)) float dryad_tanh(float x)
{
    if (fm_fabsf(x) < 1.5f)
        return x * (1.0f - (4.0f / 27.0f) * x * x);
    return (x >= 1.5f) ? 1.0f : ((x <= -1.5f) ? -1.0f : 0.0f);
}

/* Unconditionally positive, division-free 1/den for TPT-SVF den = 1 + g*(g + k) in [1.0, 3.0]:
 * Linear seed r0 = 1.38 - 0.38*den + 2 Newton-Raphson steps -> <0.35% error across the entire
 * audio/FM range and NEVER flips negative (eliminates TPT-SVF pole-flip blowups!). */
static inline __attribute__((always_inline)) float dryad_inv_den(float den)
{
    float r;
    if (!(den >= 1.0f && den <= 3.0f)) return 0.5f;
    r = 1.38f - 0.38f * den;
    r = r * (2.0f - den * r);
    r = r * (2.0f - den * r);
    return r;
}

/* Fast positive-range tan(pi * fc / sr) approx for TPT SVF, valid fc/sr in [0.0002, 0.38] */
static inline float dryad_tpt_g(float hz, float inv_sr)
{
    float w = hz * inv_sr;
    float x, x2;
    if (!(w >= 0.0004f)) w = 0.0004f;
    if (w > 0.36f) w = 0.36f;
    x = 3.14159265f * w;
    x2 = x * x;
    return x * (1.0f + x2 * (0.3333333f + 0.1333333f * x2));
}

/* Body B / Body A ratio from K3 (0..1): -12 st .. +7 st (noon) .. +24 st */
static inline float dryad_ratio_st(float k_ratio)
{
    float r = fm_clampf(k_ratio, 0.0f, 1.0f);
    if (r <= 0.5f) return -12.0f + 38.0f * r;
    return 7.0f + 34.0f * (r - 0.5f);
}

static inline __attribute__((always_inline)) float dryad_rng_f(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return (float)((int32_t)(x >> 8) - 8388608) * (1.0f / 8388608.0f);
}

/* Fast fractional delay read for pre-clamped finite d in [2.0f, DRYAD_DLEN - 3u] */
static inline __attribute__((always_inline)) float dryad_delay_read_fast(const float *buf, uint32_t wr, float d)
{
    uint32_t di = (uint32_t)d;
    float frac = d - (float)di;
    uint32_t i0 = (wr - di) & DRYAD_DMASK;
    uint32_t i1 = (i0 - 1u) & DRYAD_DMASK;
    return buf[i0] + frac * (buf[i1] - buf[i0]);
}

/* Shared sub-block loop config for dryad_run_blocks() — eliminates ~2 KiB duplicate Flash across DRYADS & TRYADS. */
typedef struct {
    dryad_body_t *bodies;
    float (*d_buf)[DRYAD_DLEN];
    dryad_bpar_t *bpar;
    dryad_sub_t *sub;
    float *sm_len, *sm_g, *sm_c, *cur_len, *cur_g, *cur_c_bg, *sag1, *sag2;
    float *sm_rev, *sag_lfo, *retrig_duck;
    uint8_t *snap_pitch;
    uint32_t *rng;
    const float *target_len, *target_g, *c_tgt, *duff, *wg_lp, *ret_base, *sv_k_base, *w_twint, *b_gain;
    float inv_sr, inv_t1a, inv_t1r, inv_t2a, inv_t2r;
    float sag_depth, fast_z, rail_sag, wg_xfm, xfm_depth, bow_mix, bow_tgt_base, bow_noise_lvl, rev_tgt;
    float out_pre, out_bias, out_dc, out_fold, out_comp;
    int nb, is_fx, excited;
} dryad_run_cfg_t;

/* Shared finish-and-run descriptor eliminating ~2.5 KiB duplicate setup Flash between DRYADS & TRYADS. */
typedef struct {
    dryad_body_t *bodies;
    float (*d_buf)[DRYAD_DLEN];
    dryad_bpar_t *bpar;
    float *sm_len, *sm_g, *sm_c, *cur_len, *cur_g, *cur_c_bg, *sag1, *sag2;
    float *sm_rev, *sag_lfo, *retrig_duck, *exc_env, *exc_atk, *exc_lp;
    uint8_t *snap_pitch;
    uint32_t *rng;
    const float (*w)[5];
    const float *freq, *c_tgt, *b_gain;
    float sr, inv_sr, kc, post_drv, cyc, vel, rev_tgt;
    float m_skin, m_metal, m_reed, m_twint;
    int nb, is_fx, excited;
} dryad_setup_t;

/* Shared noinline hot helpers (single Flash copy shared by voice.c, fx.c, DRYADS, and TRYADS!) */
#if defined(OSC_DRYAD_EXTERN) && !defined(OSC_DRYAD_IMPL)
void dryad_drive_block(float *__restrict buf, uint32_t n, float out_pre, float out_bias,
                       float out_dc, float out_fold, float out_comp, float out_gain);
void dryad_step_subblock(dryad_body_t *__restrict bodies, dryad_bpar_t *__restrict bpar, int nb,
                         const dryad_sub_t *__restrict sub, const float *__restrict in_l, const float *__restrict in_r,
                         float *__restrict out_l, float *__restrict out_r, uint32_t blk, float sum_e[3]);
void dryad_clear_bodies(dryad_body_t *b, float (*d)[DRYAD_DLEN], int nb);
void dryad_filter_coeffs(float tk, float inv_sr, float *lp_c, float *hp_c);
void dryad_knot_lerp(const float *tbl, int cols, int n_knots, float u, float *out);
void dryad_finish_and_run(const dryad_setup_t *s, const float *in_l, const float *in_r,
                          float *out_l, float *out_r, uint32_t n);
void dryad_run_blocks(const dryad_run_cfg_t *c, const float *in_l, const float *in_r,
                      float *out_l, float *out_r, uint32_t n);
void dryad_render_core(dryad_t *d, const float *in_l, const float *in_r,
                       float *out_l, float *out_r, uint32_t n, float sr, int is_fx);
#else
#ifdef OSC_DRYAD_IMPL
#define DRYAD_SHARED_ATTR __attribute__((noinline))
#else
#define DRYAD_SHARED_ATTR static __attribute__((noinline))
#endif
#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define DRYAD_MINSIZE __attribute__((minsize))
#endif
#endif
#ifndef DRYAD_MINSIZE
#define DRYAD_MINSIZE
#endif
#ifdef PLAT_RAM_CODE
#define DRYAD_RAM_CODE PLAT_RAM_CODE
#else
#define DRYAD_RAM_CODE
#endif

DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_knot_lerp(const float *tbl, int cols, int n_knots, float u, float *out)
{
    float p = fm_clampf(u, 0.0f, 1.0f) * (float)(n_knots - 1);
    int idx = (int)p;
    float f;
    int c;
    if (idx < 0) idx = 0;
    if (idx > n_knots - 2) idx = n_knots - 2;
    f = p - (float)idx;
    tbl += idx * cols;
    for (c = 0; c < cols; c++)
        out[c] = tbl[c] + f * (tbl[cols + c] - tbl[c]);
}

DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_filter_coeffs(float tk, float inv_sr, float *lp_c, float *hp_c)
{
    if (tk < 0.55f) {
        float w = 6.2831853f * (280.0f * fm_exp2f(tk * (5.2f / 0.55f))) * inv_sr;
        *lp_c = fm_clampf(w / (1.0f + w), 0.025f, 0.94f);
    } else {
        float w = (6.2831853f * 14000.0f) * inv_sr;
        *lp_c = fm_clampf(w / (1.0f + w), 0.025f, 0.94f);
    }
    if (tk > 0.45f) {
        float w = 6.2831853f * (30.0f * fm_exp2f((tk - 0.45f) * (5.9f / 0.55f))) * inv_sr;
        *hp_c = fm_clampf(1.0f / (1.0f + w), 0.45f, 0.996f);
    } else {
        *hp_c = 0.996f;
    }
}

/* Block post-resonator analog triode + West-Coast wavefold coloring stage (1 call per block instead of 256-512!). */
DRYAD_SHARED_ATTR DRYAD_RAM_CODE void dryad_drive_block(float *__restrict buf, uint32_t n, float out_pre, float out_bias,
                                                        float out_dc, float out_fold, float out_comp, float out_gain)
{
    uint32_t i;
    float g_out = 0.96f * out_gain;
    if (out_fold <= 0.001f) {
        float comp15 = out_comp * 1.15f;
        for (i = 0u; i < n; i++) {
            float s = (dryad_tanh(buf[i] * out_pre + out_bias) - out_dc) * comp15;
            buf[i] = g_out * dryad_tanh(s);
        }
    } else {
        float w_dry = (1.0f - 0.58f * out_fold) * out_comp * 1.15f;
        float w_fld = (0.72f * out_fold) * 1.15f;
        for (i = 0u; i < n; i++) {
            float driven = buf[i] * out_pre;
            float s = (dryad_tanh(driven + out_bias) - out_dc) * w_dry;
            float xf = driven * 0.52f;
            float af, tri;
            if (!(xf > -16.0f && xf < 16.0f))
                xf = (xf >= 16.0f) ? 16.0f : ((xf <= -16.0f) ? -16.0f : 0.0f);
            af = fm_fabsf(xf);
            tri = xf;
            if (af > 1.0f) {
                int k = (int)((af + 1.0f) * 0.5f);
                float m = af - 2.0f * (float)k;
                tri = (xf >= 0.0f ? m : -m);
                if (k & 1) tri = -tri;
            }
            s += dryad_tanh(tri * 1.45f) * w_fld;
            buf[i] = g_out * dryad_tanh(s);
        }
    }
}

/* Ultra-compact shared inner sub-block loop for both DRYADS (nb=2) and TRYADS (nb=3):
 * Runs with all 12 PI32V2 registers dedicated to the sample loop (zero pressure from outer setup),
 * __restrict pointers to eliminate spurious aliasing reloads across d_buf/out_l stores,
 * and 100% shared XIP icache lines across both cores. */
DRYAD_SHARED_ATTR DRYAD_RAM_CODE void dryad_step_subblock(dryad_body_t *__restrict bodies, dryad_bpar_t *__restrict bpar, int nb,
                                           const dryad_sub_t *__restrict sub, const float *__restrict in_l, const float *__restrict in_r,
                                           float *__restrict out_l, float *__restrict out_r, uint32_t blk, float sum_e[3])
{
    uint32_t i;
    int b;
    float py[3];
    float exc_env = *sub->exc_env;
    float exc_atk = *sub->exc_atk;
    float exc_lp  = *sub->exc_lp;
    float exc_lp_c = sub->exc_lp_c;
    float exc_decay = sub->exc_decay;
    float exc_bump = sub->exc_bump;
    float vel = sub->vel;
    uint32_t rng  = *sub->rng;
    float body_scale = sub->body_scale, body_norm = sub->body_norm;
    float sv_ceil = sub->sv_ceil, inv_sv_ceil = sub->inv_sv_ceil;
    float rev_mix = sub->rev_mix;
    int is_fx = sub->is_fx;

    for (b = 0; b < nb; b++) {
        py[b] = bodies[b].prev_y;
        sum_e[b] = 0.0f;
    }
    if (nb < 3) py[2] = 0.0f;

    for (i = 0u; i < blk; i++) {
        float noise = dryad_rng_f(&rng);
        float ext[3], out_b[3];

        exc_lp += exc_lp_c * (noise - exc_lp);
        if (is_fx) {
            float il = in_l ? in_l[i] : 0.0f;
            float ir = in_r ? in_r[i] : il;
            if (!dryad_is_finite(il)) il = 0.0f;
            if (!dryad_is_finite(ir)) ir = 0.0f;
            if (nb == 2) {
                ext[0] = il * 0.92f + ir * 0.16f;
                ext[1] = ir * 0.92f + il * 0.16f;
            } else {
                ext[0] = il * 0.90f + ir * 0.12f;
                ext[1] = 0.56f * (il + ir);
                ext[2] = ir * 0.90f + il * 0.12f;
            }
        } else if (exc_env > 1e-5f) {
            float strike;
            exc_atk += 0.012f * (1.0f - exc_atk);
            strike = (exc_lp * 0.90f + exc_env * exc_env * (1.0f - exc_atk) * exc_bump)
                   * exc_env * exc_atk * vel;
            exc_env *= exc_decay;
            for (b = 0; b < nb; b++) {
                float wn = (b == 2) ? noise : exc_lp;
                ext[b] = strike * bpar[b].strike_g + wn * bpar[b].whisp_g;
            }
        } else {
            for (b = 0; b < nb; b++) {
                float wn = (b == 2) ? noise : exc_lp;
                ext[b] = wn * bpar[b].whisp_g;
            }
        }

        for (b = 0; b < nb; b++) {
            dryad_body_t *__restrict bs = &bodies[b];
            dryad_bpar_t *__restrict bp = &bpar[b];
            uint8_t mode = bp->mode;
            float y_fwd = py[bp->fwd_i];
            float raw_fb = (rev_mix != 0.0f) ? (y_fwd + rev_mix * py[bp->rev_i]) : y_fwd;
            float flp = bs->f_lp, hp, co, fm_in, y_wg = 0.0f, y_sv = 0.0f, yb, ob, opy;

            bp->c_cur += bp->d_c;
            flp += bp->f_lp_c * (raw_fb - flp);
            hp = bp->f_hp_c * (bs->f_hp_y + flp - bs->f_hp_x);
            bs->f_lp = flp;
            bs->f_hp_x = flp;
            bs->f_hp_y = hp;

            co = (dryad_tanh(hp * bp->c_cur + bp->b_bias) - bp->b_dc) * bp->b_norm;
            if (bp->b_fold > 0.002f) {
                float cf3 = co * (1.0f - 2.0f * co * co) * 1.45f;
                co += bp->b_fold * (cf3 - co);
            }

            /* y_fwd is already soft-bounded in [-2, +2], so y_fwd * 0.5f is smoothly in [-1, +1] */
            fm_in = y_fwd * 0.5f;

            if (mode != 1u) {
                float *__restrict dbuf = bp->d_buf;
                float len_m = bp->len_cur + bp->d_len;
                float rd, sig, bow, wr_raw, wr_val, lp_s, wdc;
                uint32_t wr = bs->wr;
                bp->len_cur = len_m;
                if (bp->len_fm != 0.0f) {
                    float fml = bs->fm_lp + 0.14f * (fm_in - bs->fm_lp);
                    bs->fm_lp = fml;
                    len_m += bp->len_fm * fml;
                }
                len_m = fm_clampf(len_m, 4.0f, (float)(DRYAD_DLEN - 6u));
                rd = dryad_delay_read_fast(dbuf, wr, len_m);
                if (bp->w_reed > 0.005f) {
                    float rd_h = dryad_delay_read_fast(dbuf, wr, 0.5f * len_m);
                    rd += bp->w_reed * (-rd - rd_h);
                }
                lp_s = bs->lp + bp->lp_eff * (rd - bs->lp);
                wdc = bs->wg_dc + 0.004f * (lp_s - bs->wg_dc);
                bs->lp = lp_s;
                bs->wg_dc = wdc;
                sig = lp_s - wdc;
                if (bp->disp > 0.01f) {
                    float y1 = bp->disp * (sig - bs->ap_y) + bs->ap_x;
                    bs->ap_x = sig;
                    bs->ap_y = y1;
                    sig = y1;
                }
                bow = (bp->def != 0.0f) ? (bp->def * 0.52f * dryad_tanh(sig * 2.6f)) : 0.0f;
                wr_raw = (sig * bp->ret + bow + ext[b] * bp->ext_wg + co * bp->co_wg + bp->therm * noise) * body_scale;
                wr_val = (dryad_tanh(wr_raw + bp->body_bias) - bp->body_dc) * body_norm;
                wr = (wr + 1u) & DRYAD_DMASK;
                bs->wr = wr;
                dbuf[wr] = wr_val;
                y_wg = sig;
            }

            if (mode != 0u) {
                float gc = bp->g_cur + bp->d_g;
                float g, a1, a2, a3, ic1 = bs->sv_ic1, ic2 = bs->sv_ic2;
                float sv_bow, self_s, ex, v3, v1, v2;
                bp->g_cur = gc;
                g = fm_clampf(gc + bp->g_fm * fm_in, 0.003f, 0.85f);
                a1 = dryad_inv_den(1.0f + g * (g + bp->sv_k));
                a2 = g * a1;
                a3 = g * a2;
                sv_bow = (bp->def != 0.0f) ? (bp->def * 0.88f * dryad_tanh(ic1 * 3.0f)) : 0.0f;
                self_s = (bp->self_g > 0.0f) ? (bp->self_g * dryad_tanh(ic1 * 1.8f)) : 0.0f;
                ex = ext[b] * bp->ext_sv + co * bp->sv_cg + y_wg * 0.20f + bp->therm * 3.2f * noise + sv_bow + self_s;
                v3 = ex - ic2;
                v1 = a1 * ic1 + a2 * v3;
                v2 = ic2 + a2 * ic1 + a3 * v3;
                bs->sv_ic1 = sv_ceil * dryad_tanh((2.0f * v1 - ic1) * inv_sv_ceil);
                bs->sv_ic2 = sv_ceil * dryad_tanh((2.0f * v2 - ic2) * inv_sv_ceil);
                y_sv = v1 * 1.10f + v2 * 0.42f;
            }

            yb = (mode == 0u) ? y_wg
               : ((mode == 1u) ? y_sv : (y_wg + bp->svf_blend * (y_sv - y_wg)));
            ob = yb - bs->dc_x + 0.996f * bs->dc_y;
            bs->dc_x = yb;
            bs->dc_y = ob;
            /* Equivalent to 2.0f * dryad_tanh(ob * 0.5f) without 2 extra muls on the hot path */
            if (fm_fabsf(ob) < 3.0f)
                opy = ob * (1.0f - (1.0f / 27.0f) * ob * ob);
            else
                opy = (ob >= 3.0f) ? 2.0f : ((ob <= -3.0f) ? -2.0f : 0.0f);
            sum_e[b] += fm_fabsf(opy);
            out_b[b] = opy;
        }

        for (b = 0; b < nb; b++) py[b] = out_b[b];

        if (nb == 2) {
            if (is_fx) {
                out_l[i] = 0.78f * py[0] + 0.22f * py[1];
                if (out_r) out_r[i] = 0.78f * py[1] + 0.22f * py[0];
            } else {
                out_l[i] = 0.76f * py[0] + 0.68f * py[1];
            }
        } else {
            if (is_fx) {
                out_l[i] = 0.64f * py[0] + 0.40f * py[1] + 0.16f * py[2];
                if (out_r) out_r[i] = 0.16f * py[0] + 0.40f * py[1] + 0.64f * py[2];
            } else {
                out_l[i] = 0.58f * py[0] + 0.54f * py[1] + 0.50f * py[2];
            }
        }
    }

    for (b = 0; b < nb; b++) {
        bodies[b].prev_y = py[b];
        bodies[b].dc_y = fm_flush(bodies[b].dc_y);
    }
    *sub->exc_env = exc_env;
    *sub->exc_atk = exc_atk;
    *sub->exc_lp  = exc_lp;
    *sub->rng     = rng;
}

DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_clear_bodies(dryad_body_t *b, float (*d)[DRYAD_DLEN], int nb)
{
    uint32_t i;
    int k;
    for (k = 0; k < nb; k++) {
        for (i = 0u; i < DRYAD_DLEN; i++) d[k][i] = 0.0f;
        b[k].lp = b[k].wg_dc = b[k].ap_x = b[k].ap_y = 0.0f;
        b[k].sv_ic1 = b[k].sv_ic2 = 0.0f;
        b[k].f_lp = b[k].f_hp_x = b[k].f_hp_y = 0.0f;
        b[k].dc_x = b[k].dc_y = b[k].fm_lp = b[k].env = b[k].prev_y = 0.0f;
    }
}
#endif

#if defined(OSC_DRYAD_EXTERN) && !defined(OSC_DRYAD_IMPL)
void dryad_init(dryad_t *d, uint32_t seed);
void dryad_set_params(dryad_t *d, float couple, float drive, float ratio,
                      float filter, float cycle, float morph);
#else
DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_init(dryad_t *d, uint32_t seed)
{
    __builtin_memset(d, 0, sizeof(*d));
    d->sm_len[0] = d->cur_len[0] = 168.0f;
    d->sm_len[1] = d->cur_len[1] = 112.0f;
    d->sm_g[0]   = d->cur_g[0]   = 0.018f;
    d->sm_g[1]   = d->cur_g[1]   = 0.028f;
    d->sm_c[0]   = d->cur_c_bg[0] = 0.30f;
    d->sm_c[1]   = d->cur_c_bg[1] = 0.16f;
    d->sm_drive = d->k_drive = 0.30f;
    d->sm_filter = d->k_filter = 0.50f;
    d->k_couple = 0.45f;
    d->k_ratio = 0.50f;
    d->k_cycle = 0.20f;
    d->note = 60.0f;
    d->vel = 1.0f;
    d->rng = seed ? seed : 0x44525941u;
    d->snap_pitch = 1u;
}

DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_set_params(dryad_t *d, float couple, float drive, float ratio,
                                                      float filter, float cycle, float morph)
{
    d->k_couple = fm_clampf(couple, 0.0f, 1.0f);
    d->k_drive  = fm_clampf(drive,  0.0f, 1.0f);
    d->k_ratio  = fm_clampf(ratio,  0.0f, 1.0f);
    d->k_filter = fm_clampf(filter, 0.0f, 1.0f);
    d->k_cycle  = fm_clampf(cycle,  0.0f, 1.0f);
    d->k_morph  = fm_clampf(morph,  0.0f, 1.0f);
}
#endif

static inline void dryad_set_note(dryad_t *d, float midi_note)
{
    d->note = fm_clampf(midi_note, 24.0f, 108.0f);
}

static inline void dryad_trigger(dryad_t *d, float midi_note, float vel)
{
    d->note = fm_clampf(midi_note, 24.0f, 108.0f);
    d->vel = fm_clampf(vel, 0.05f, 1.0f);
    d->exc_env = 1.0f;
    d->exc_atk = 0.0f;
    if (!d->excited || (d->b[0].env + d->b[1].env < 0.002f)) {
        d->snap_pitch = 1u;
    } else {
        d->retrig_duck = 1.0f;
    }
    d->excited = 1u;
}

/* 5-knot 4-regime asymmetric + antiphase coupling matrix across K1 COUPLE (0..1) */
static const float DRYAD_C_KNOTS[5][2] = {
    { 0.00f,  0.00f },
    { 0.16f,  0.14f },
    { 0.58f,  0.18f },
    { 0.78f, -0.68f },
    { 1.32f,  1.22f }
};

#if !defined(OSC_DRYAD_EXTERN) || defined(OSC_DRYAD_IMPL)
DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_run_blocks(const dryad_run_cfg_t *c, const float *in_l, const float *in_r,
                                                      float *out_l, float *out_r, uint32_t n);

/* Shared post-drive / sag / per-body / snap / cfg setup for both DRYADS (nb=2) & TRYADS (nb=3). */
DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_finish_and_run(const dryad_setup_t *s, const float *in_l, const float *in_r,
                                                          float *out_l, float *out_r, uint32_t n)
{
    static const float FK[2][40] = {
        /* 0: DRYAD (2-body) */
        { 1.5f, 0.16f, 0.032f, 3.2f, 5.2f, 0.34f, 0.18f, 0.65f, 0.18f, 0.92f,
          0.34f, 1.72f, 0.72f, 0.76f, 0.018f, 0.042f, 0.140f, 0.026f, 0.050f, 0.060f,
          0.220f, 0.50f, 0.22f, 0.14f, 0.10f, 0.042f, 0.048f, 0.032f, 0.026f, 0.0055f,
          0.022f, 0.014f, 0.010f, 0.22f, 0.36f, 0.40f, 0.46f, 0.52f, 0.31f, 0.015f },
        /* 1: TRYAD (3-body) */
        { 1.4f, 0.15f, 0.030f, 3.0f, 5.0f, 0.32f, 0.16f, 0.62f, 0.16f, 0.90f,
          0.30f, 1.70f, 0.70f, 0.72f, 0.020f, 0.045f, 0.145f, 0.028f, 0.052f, 0.065f,
          0.230f, 0.46f, 0.20f, 0.12f, 0.08f, 0.032f, 0.038f, 0.000f, 0.022f, 0.0052f,
          0.024f, 0.012f, 0.008f, 0.24f, 0.38f, 0.42f, 0.48f, 0.48f, 0.26f, 0.013f },
    };
    static const float BR[4][4] = {
        { 0.961f, 0.965f, 0.958f, 0.964f }, /* dryad osc */
        { 0.913f, 0.920f, 0.925f, 0.920f }, /* dryad fx  */
        { 0.962f, 0.966f, 0.956f, 0.966f }, /* tryad osc */
        { 0.912f, 0.920f, 0.922f, 0.920f }, /* tryad fx  */
    };
    static const float BK[3][18] = {
        /* duff(4), wg_lp(4), disp(4), ret_ceil, sv_k0, sv_k1, ext_wg, ext_sv, co_wg */
        { 0.02f, 0.30f, 0.05f, 0.02f, 0.38f, 0.54f, 0.78f, 0.56f, 0.04f, 0.44f, 0.54f, 0.06f,
          0.996f, 0.088f, 0.076f, 0.78f, 1.15f, 0.48f },
        { 0.03f, 0.34f, 0.07f, 0.02f, 0.34f, 0.48f, 0.82f, 0.52f, 0.10f, 0.36f, 0.64f, 0.08f,
          0.996f, 0.092f, 0.080f, 0.74f, 1.05f, 0.50f },
        { 0.02f, 0.30f, 0.06f, 0.02f, 0.36f, 0.52f, 0.80f, 0.54f, 0.05f, 0.42f, 0.58f, 0.06f,
          0.995f, 0.090f, 0.078f, 0.72f, 1.05f, 0.42f },
    };
    static const float STRIKE_G[5] = { 1.15f, 0.72f, 1.05f, 0.72f, 0.54f };
    static const uint8_t FWD_IDX3[3] = { 2u, 0u, 1u };
    static const uint8_t REV_IDX3[3] = { 1u, 2u, 0u };
    int nb = s->nb, is_tri = (nb == 3), is_fx = s->is_fx, b;
    const float *K = FK[is_tri];
    const float *R = BR[is_tri * 2 + (is_fx != 0)];
    float kc = s->kc, cyc = s->cyc, drv = s->post_drv, drv2 = drv * drv;
    float sust_zone = kc * (1.35f - 0.35f * kc);
    float body_drv  = 1.0f + K[0] * drv2;
    float body_bias = K[1] * drv;
    float body_dc   = dryad_tanh(body_bias);
    float rail_sag  = K[2] * drv;
    float out_pre   = 1.0f + K[3] * drv + K[4] * drv2;
    float out_bias  = K[5] * drv;
    float out_dc    = dryad_tanh(out_bias);
    float out_fold  = (K[6] * drv + K[7] * drv2) * (1.0f + K[8] * s->m_metal + 0.16f * s->m_twint);
    float out_comp  = 1.0f / (1.0f + 0.12f * drv);
    float bow_mix   = is_fx ? 0.0f : fm_clampf(cyc * (1.0f / 0.15f), 0.0f, 1.0f);
    float sag_thr   = K[10];
    float sag_lin   = cyc > sag_thr ? fm_clampf((cyc - sag_thr) / (1.0f - sag_thr), 0.0f, 1.0f) : 0.0f;
    float sag_depth = sag_lin * (K[11] - K[12] * sag_lin);
    float fast_z    = cyc > 0.72f ? fm_clampf((cyc - 0.72f) * (1.0f / 0.28f), 0.0f, 1.0f) : 0.0f;
    float spd_scale = 1.0f - K[13] * fast_z;
    float t1a = (K[14] + 0.022f * sag_lin) * spd_scale;
    float t1r = (K[15] + K[16] * sag_lin) * spd_scale;
    float t2a = (K[17] + K[18] * sag_lin) * spd_scale;
    float t2r = (K[19] + K[20] * sag_lin) * spd_scale;
    float xfm_depth = (K[21] * s->m_twint + K[22] * s->m_metal + K[23] * s->m_reed + K[24])
                    * (0.18f + 0.82f * kc) * (0.65f + 0.35f * cyc);
    float wg_xfm    = (K[25] + K[26] * s->m_metal + K[27] * s->m_skin + K[28] * s->m_reed + 0.014f * s->m_twint)
                    * kc * kc * (0.65f + 0.35f * cyc);
    float therm     = (kc > 0.52f && (is_fx || bow_mix > 0.25f))
                    ? ((kc - 0.52f) * K[29] * (1.0f + 1.4f * sag_depth) * (is_fx ? 1.0f : bow_mix)) : 0.0f;
    float pluck_damp = is_fx ? 0.0f : ((1.0f - bow_mix) * (K[30] - 0.012f * kc));
    float target_len[3], target_g[3], duff[3], wg_lp[3], ret_base[3], sv_k_base[3], w_twint[3];
    dryad_sub_t sub;
    dryad_run_cfg_t cfg;

    if (out_fold > K[9]) out_fold = K[9];

    for (b = 0; b < nb; b++) {
        const float *B = BK[is_tri ? 2 : b];
        float ww = s->w[b][0], ws = s->w[b][1], wm = s->w[b][2], wr = s->w[b][3], wt = s->w[b][4];
        float sgn = (b == 1) ? -1.0f : 1.0f;
        float base_r = R[0] * ww + R[1] * ws + R[2] * wm + R[3] * wr + 0.930f * wt;
        float sv_f;
        dryad_bpar_t *bp = &s->bpar[b];
        duff[b]      = B[0] * ww + B[1] * ws + B[2] * wm + B[3] * wr;
        wg_lp[b]     = B[4] * ww + B[5] * ws + B[6] * wm + B[7] * wr + 0.62f * wt;
        bp->disp     = B[8] * ww + B[9] * ws + B[10] * wm + B[11] * wr;
        ret_base[b]  = base_r + (B[12] - base_r) * sust_zone - pluck_damp;
        sv_k_base[b] = B[13] - B[14] * sust_zone + pluck_damp * 1.8f;
        bp->ext_wg   = B[15];
        bp->ext_sv   = B[16];
        bp->co_wg    = B[17];
        bp->strike_g = STRIKE_G[is_tri ? (2 + b) : b];
        bp->fwd_i    = is_tri ? FWD_IDX3[b] : (uint8_t)(b ^ 1);
        bp->rev_i    = is_tri ? REV_IDX3[b] : 0u;
        if (is_tri)
            sv_f = fm_clampf(s->freq[b] * (b == 1 ? (1.0f + 0.10f * ww) : 1.0f), 35.0f, 10500.0f);
        else
            sv_f = (b == 0) ? fm_clampf(s->freq[0], 35.0f, 9500.0f)
                            : fm_clampf(s->freq[1] * (1.0f + 0.18f * ww + 0.12f * wr), 45.0f, 11000.0f);
        target_len[b] = fm_clampf((s->sr / fm_clampf(s->freq[b], 44.0f, 5500.0f)) - 1.5f, 4.0f, (float)(DRYAD_DLEN - 6u));
        target_g[b]   = dryad_tpt_g(sv_f, s->inv_sr);
        w_twint[b]    = wt;

        bp->d_buf     = s->d_buf[b];
        bp->body_bias = sgn * body_bias;
        bp->body_dc   = sgn * body_dc;
        bp->therm     = sgn * therm;
        bp->svf_blend = wt;
        bp->w_reed    = wr;
        bp->mode      = (wt <= 0.005f) ? 0u : ((wt >= 0.995f) ? 1u : 2u);
        if (bp->mode == 0u) { s->bodies[b].sv_ic1 = 0.0f; s->bodies[b].sv_ic2 = 0.0f; }
        if (bp->mode == 1u) { s->bodies[b].lp = 0.0f; s->bodies[b].wg_dc = 0.0f; s->bodies[b].ap_x = s->bodies[b].ap_y = 0.0f; }
    }

    if (*s->snap_pitch) {
        for (b = 0; b < nb; b++) {
            s->sm_len[b]   = s->cur_len[b] = target_len[b];
            s->sm_g[b]     = s->cur_g[b]   = target_g[b];
            s->sm_c[b]     = s->c_tgt[b];
            s->cur_c_bg[b] = s->c_tgt[b] * s->b_gain[b];
        }
        if (s->sm_rev) *s->sm_rev = s->rev_tgt;
        *s->snap_pitch = 0u;
    }

    sub.body_scale  = body_drv * (1.0f / 1.35f);
    sub.body_norm   = 1.35f / (1.0f + 0.92f * (body_drv - 1.0f));
    sub.sv_ceil     = 1.50f / (1.0f + 0.18f * drv);
    sub.inv_sv_ceil = 1.0f / sub.sv_ceil;
    sub.exc_decay   = 1.0f - fm_clampf(s->inv_sr / (0.022f + K[31] * s->w[0][0] + K[32] * s->w[0][1]), 0.0003f, 0.05f);
    sub.exc_lp_c    = K[33] * s->w[0][0] + K[34] * s->w[0][1]
                    + 0.54f * s->w[0][2] + K[35] * s->w[0][3] + K[36] * s->w[0][4];
    sub.exc_bump    = K[37];
    sub.rev_mix     = 0.0f;
    sub.exc_env     = s->exc_env;
    sub.exc_atk     = s->exc_atk;
    sub.exc_lp      = s->exc_lp;
    sub.vel         = s->vel;
    sub.rng         = s->rng;
    sub.is_fx       = is_fx;

    cfg.bodies = s->bodies; cfg.d_buf = s->d_buf; cfg.bpar = s->bpar; cfg.sub = &sub;
    cfg.sm_len = s->sm_len; cfg.sm_g = s->sm_g; cfg.sm_c = s->sm_c;
    cfg.cur_len = s->cur_len; cfg.cur_g = s->cur_g; cfg.cur_c_bg = s->cur_c_bg;
    cfg.sag1 = s->sag1; cfg.sag2 = s->sag2;
    cfg.sm_rev = s->sm_rev; cfg.sag_lfo = s->sag_lfo; cfg.retrig_duck = s->retrig_duck;
    cfg.snap_pitch = s->snap_pitch; cfg.rng = s->rng;
    cfg.target_len = target_len; cfg.target_g = target_g; cfg.c_tgt = s->c_tgt;
    cfg.duff = duff; cfg.wg_lp = wg_lp; cfg.ret_base = ret_base; cfg.sv_k_base = sv_k_base;
    cfg.w_twint = w_twint; cfg.b_gain = s->b_gain;
    cfg.inv_sr = s->inv_sr;
    cfg.inv_t1a = 1.0f / t1a; cfg.inv_t1r = 1.0f / t1r;
    cfg.inv_t2a = 1.0f / t2a; cfg.inv_t2r = 1.0f / t2r;
    cfg.sag_depth = sag_depth; cfg.fast_z = fast_z; cfg.rail_sag = rail_sag;
    cfg.wg_xfm = wg_xfm; cfg.xfm_depth = xfm_depth;
    cfg.bow_mix = bow_mix;
    cfg.bow_tgt_base  = is_fx ? 0.0f : (K[38] * bow_mix * (1.0f - 0.22f * kc) * s->vel);
    cfg.bow_noise_lvl = is_fx ? 0.0f : (K[39] * bow_mix * (0.45f + 0.55f * (1.0f - kc)) * s->vel);
    cfg.rev_tgt = s->rev_tgt;
    cfg.out_pre = out_pre; cfg.out_bias = out_bias; cfg.out_dc = out_dc;
    cfg.out_fold = out_fold; cfg.out_comp = out_comp;
    cfg.nb = nb; cfg.is_fx = is_fx; cfg.excited = s->excited;
    dryad_run_blocks(&cfg, in_l, in_r, out_l, out_r, n);
}

DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_render_core(dryad_t *d, const float *in_l, const float *in_r,
                                         float *out_l, float *out_r, uint32_t n, float sr, int is_fx)
{
    float inv_sr = sr > 1.0f ? (1.0f / sr) : (1.0f / 44100.0f);
    float w[2][5], f[2], c_tgt[2], bg[2];
    float f_lp_c, f_hp_c;
    dryad_bpar_t bpar[2];
    dryad_setup_t s;
    int b;

    if (d->snap_pitch) {
        d->sm_morph  = d->k_morph;
        d->sm_drive  = d->k_drive;
        d->sm_filter = d->k_filter;
    } else {
        float a_p = fm_clampf(0.010f * (float)(n > 32u ? 32u : n), 0.01f, 0.30f);
        d->sm_morph  += a_p * (d->k_morph  - d->sm_morph);
        d->sm_drive  += a_p * (d->k_drive  - d->sm_drive);
        d->sm_filter += a_p * (d->k_filter - d->sm_filter);
    }
    dryad_morph_weights(d->sm_morph, w[0], w[1]);

    s.m_skin  = 0.5f * (w[0][1] + w[1][1]);
    s.m_metal = 0.5f * (w[0][2] + w[1][2]);
    s.m_reed  = 0.5f * (w[0][3] + w[1][3]);
    s.m_twint = 0.5f * (w[0][4] + w[1][4]);

    f[0] = 440.0f * fm_exp2f((d->note - 69.0f) * (1.0f / 12.0f));
    f[1] = f[0] * fm_exp2f(dryad_ratio_st(d->k_ratio) * (1.0f / 12.0f));
    dryad_knot_lerp(&DRYAD_C_KNOTS[0][0], 2, 5, d->k_couple, c_tgt);
    dryad_filter_coeffs(d->sm_filter, inv_sr, &f_lp_c, &f_hp_c);

    {
        float drv = d->sm_drive, drv2 = drv * drv;
        float bridge_gain = 1.0f + 2.4f * drv + 5.2f * drv2;
        float bridge_bias = 0.38f * drv;
        float bridge_dc   = dryad_tanh(bridge_bias);
        float bridge_norm = 1.0f / (1.0f + 0.55f * drv);
        float bridge_fold = (0.30f + 0.42f * s.m_metal + 0.28f * s.m_twint) * drv2;
        bg[0] = bg[1] = bridge_gain;
        for (b = 0; b < 2; b++) {
            float sgn = (b == 0) ? 1.0f : -1.0f;
            bpar[b].f_lp_c = f_lp_c;
            bpar[b].f_hp_c = f_hp_c;
            bpar[b].b_bias = sgn * bridge_bias;
            bpar[b].b_dc   = sgn * bridge_dc;
            bpar[b].b_norm = bridge_norm;
            bpar[b].b_fold = bridge_fold;
        }
    }

    s.bodies = d->b; s.d_buf = d->d; s.bpar = bpar;
    s.sm_len = d->sm_len; s.sm_g = d->sm_g; s.sm_c = d->sm_c;
    s.cur_len = d->cur_len; s.cur_g = d->cur_g; s.cur_c_bg = d->cur_c_bg;
    s.sag1 = d->sag1; s.sag2 = d->sag2; s.sm_rev = 0;
    s.sag_lfo = &d->sag_lfo; s.retrig_duck = &d->retrig_duck;
    s.exc_env = &d->exc_env; s.exc_atk = &d->exc_atk; s.exc_lp = &d->exc_lp;
    s.snap_pitch = &d->snap_pitch; s.rng = &d->rng;
    s.w = w; s.freq = f; s.c_tgt = c_tgt; s.b_gain = bg;
    s.sr = sr; s.inv_sr = inv_sr; s.kc = d->k_couple; s.post_drv = d->sm_drive;
    s.cyc = d->k_cycle; s.vel = d->vel; s.rev_tgt = 0.0f;
    s.nb = 2; s.is_fx = is_fx; s.excited = d->excited;
    dryad_finish_and_run(&s, in_l, in_r, out_l, out_r, n);
}

DRYAD_SHARED_ATTR DRYAD_MINSIZE void dryad_run_blocks(const dryad_run_cfg_t *c, const float *in_l, const float *in_r,
                                                      float *out_l, float *out_r, uint32_t n)
{
    static const float RK[2][19] = {
        /* 0: DRYAD (2-body) */
        { 0.00022f, 0.00060f, 0.50f, 0.10f, 4.8f, 1.90f, 0.04f, 0.028f, 0.96f, 0.032f,
          10.0f, 0.25f, 0.46f, 0.45f, 0.30f, 0.85f, 0.46f, 0.62f, 0.055f },
        /* 1: TRYAD (3-body) */
        { 0.00020f, 0.00050f, 0.48f, 0.11f, 4.6f, 1.85f, 0.05f, 0.022f, 0.95f, 0.028f,
          8.0f,  0.22f, 0.44f, 0.40f, 0.28f, 0.82f, 0.42f, 0.60f, 0.052f },
    };
    static const float INV_SAG[2][3] = { { 1.0f / 0.72f, 1.0f / 1.44f, 0.0f }, { 1.0f, 1.0f / 1.24f, 1.0f / 0.80f } };
    static const float WHISP_SGN[3]  = { 1.0f, -1.0f, 0.65f };
    int nb = c->nb, is_tri = (nb == 3), b;
    const float *k = RK[is_tri];
    uint32_t off = 0u;
    int bad = 0;

    while (off < n) {
        uint32_t blk = n - off;
        if (blk > 32u) blk = 32u;
        float inv_blk = 1.0f / (float)blk;
        float dt_blk = (float)blk * c->inv_sr;
        float a_len = fm_clampf(0.015f * (float)blk, 0.015f, 0.50f);
        float a_g   = fm_clampf(0.020f * (float)blk, 0.020f, 0.60f);
        float a_c   = fm_clampf(0.012f * (float)blk, 0.012f, 0.45f);
        float len_end[3], g_end[3], c_end[3], choke[3], sum_e[3];
        float duck, duck_c, max_dlen, avg_env = 0.0f;

        if (c->sm_rev) {
            *c->sm_rev += a_c * (c->rev_tgt - *c->sm_rev);
            c->sub->rev_mix = *c->sm_rev * 0.55f;
        }
        {
            float n_blk = dryad_rng_f(c->rng);
            float lr = k[0] + k[1] * c->fast_z;
            *c->sag_lfo += fm_clampf(lr * (float)blk, 0.001f, 0.28f) * (n_blk * k[2] - *c->sag_lfo);
        }

        duck = *c->retrig_duck;
        if (duck > 1e-4f) {
            float sd1 = 1.0f - fm_clampf(0.035f * duck * (float)blk, 0.0f, 0.75f);
            float sd2 = 1.0f - fm_clampf(0.030f * duck * (float)blk, 0.0f, 0.65f);
            *c->retrig_duck *= (1.0f - fm_clampf(0.010f * (float)blk, 0.01f, 0.60f));
            for (b = 0; b < nb; b++) { c->sag1[b] *= sd1; c->sag2[b] *= sd2; }
        } else {
            duck = 0.0f;
            *c->retrig_duck = 0.0f;
        }

        if (is_tri)
            avg_env = (c->bodies[0].env + c->bodies[1].env + c->bodies[2].env) * (1.0f / 3.0f);
        duck_c = 1.0f - 0.35f * duck;
        max_dlen = 0.45f * (float)blk;

        for (b = 0; b < nb; b++) {
            float e_drv = is_tri ? (0.68f * avg_env + 0.32f * c->bodies[b].env)
                                 : (0.62f * c->bodies[b].env + 0.38f * c->bodies[b ^ 1].env);
            float led = fm_clampf((e_drv - k[3]) * k[4], 0.0f, 1.0f);
            float inv_sc = dt_blk * INV_SAG[is_tri][b];
            float c1 = fm_clampf(inv_sc * (led > c->sag1[b] ? c->inv_t1a : c->inv_t1r), 0.001f, 0.65f);
            float c2, ch;
            c->sm_len[b] += a_len * (c->target_len[b] - c->sm_len[b]);
            c->sm_g[b]   += a_g   * (c->target_g[b]   - c->sm_g[b]);
            c->sm_c[b]   += a_c   * (c->c_tgt[b]      - c->sm_c[b]);
            c->sag1[b]   += c1 * (led - c->sag1[b]);
            c2 = fm_clampf(inv_sc * (c->sag1[b] > c->sag2[b] ? c->inv_t2a : c->inv_t2r), 0.001f, 0.55f);
            c->sag2[b]   += c2 * (c->sag1[b] - c->sag2[b]);
            ch = c->sag_depth * fm_clampf(c->sag2[b] * k[5] - k[6], 0.0f, 1.0f);
            if (ch > 1.0f) ch = 1.0f;
            choke[b] = ch;
        }

        for (b = 0; b < nb; b++) {
            int src = is_tri ? b : (b ^ 1);
            float sgn = (is_tri || b == 0) ? 1.0f : -1.0f;
            float ch = choke[b], ch_s = choke[src];
            float eb = fm_minf(c->bodies[b].env, 1.15f);
            float len_tgt = c->sm_len[b] * (1.0f - c->duff[b] * eb * eb + c->rail_sag * eb + k[7] * ch);
            float c_raw = c->sm_c[src] * (1.0f - k[8] * ch_s);
            float lfo_m = 1.0f + (is_tri ? 0.12f : -0.15f * sgn) * c->sag_depth * (*c->sag_lfo);
            float c_mag = fm_fabsf(c_raw);
            float duff_g = is_tri ? 0.42f : (b == 0 ? 0.45f : 0.50f);
            dryad_bpar_t *bp = &c->bpar[b];

            c_end[b]   = c_raw * lfo_m * duck_c * c->b_gain[b];
            len_end[b] = c->cur_len[b] + fm_clampf(len_tgt - c->cur_len[b], -max_dlen, max_dlen);
            g_end[b]   = c->sm_g[b] * (1.0f + c->duff[b] * duff_g * eb - c->rail_sag * eb - k[9] * ch);

            bp->len_cur = c->cur_len[b];
            bp->d_len   = (len_end[b] - c->cur_len[b]) * inv_blk;
            bp->len_fm  = sgn * fm_minf(c->sm_len[b] * c->wg_xfm, k[10]);
            bp->g_cur   = c->cur_g[b];
            bp->d_g     = (g_end[b] - c->cur_g[b]) * inv_blk;
            bp->g_fm    = sgn * c->sm_g[b] * c->xfm_depth * ((!is_tri && b) ? 0.78f : 0.72f);
            bp->c_cur   = c->cur_c_bg[b];
            bp->d_c     = (c_end[b] - c->cur_c_bg[b]) * inv_blk;
            bp->ret     = c->ret_base[b] - k[11] * ch - 0.06f * duck;
            bp->sv_k    = c->sv_k_base[b] + k[12] * ch;
            bp->lp_eff  = c->wg_lp[b] * (1.0f - k[13] * ch);
            bp->whisp_g = (!c->is_fx && c->excited) ? (WHISP_SGN[b] * c->bow_noise_lvl * (1.0f - 0.88f * ch)) : 0.0f;
            bp->def     = (!c->is_fx && c->excited && c->bow_mix > 0.001f)
                        ? fm_clampf(c->bow_tgt_base * (1.0f - 0.94f * ch) - c->bodies[b].env, -0.05f, k[14]) : 0.0f;
            bp->self_g  = (c->w_twint[b] > 0.05f && c_mag > 0.22f) ? (c->w_twint[b] * (c_mag - 0.22f) * k[15]) : 0.0f;
            bp->sv_cg   = k[16] + k[17] * bp->sv_k;
        }

#ifdef PLAT_FAR
        PLAT_FAR(dryad_step_subblock)(c->bodies, c->bpar, nb, c->sub,
                                      in_l ? (in_l + off) : 0, in_r ? (in_r + off) : 0,
                                      out_l + off, out_r ? (out_r + off) : 0, blk, sum_e);
#else
        dryad_step_subblock(c->bodies, c->bpar, nb, c->sub,
                            in_l ? (in_l + off) : 0, in_r ? (in_r + off) : 0,
                            out_l + off, out_r ? (out_r + off) : 0, blk, sum_e);
#endif

        for (b = 0; b < nb; b++) {
            float avg = sum_e[b] * inv_blk;
            c->cur_len[b]  = len_end[b];
            c->cur_g[b]    = g_end[b];
            c->cur_c_bg[b] = c_end[b];
            c->bodies[b].env += (avg > c->bodies[b].env ? 0.55f : k[18]) * (avg - c->bodies[b].env);
        }
        off += blk;
    }

    /* Post-resonator drive & wavefold stage once per block (trimmed headroom prevents hot-sat clipping). */
#ifdef PLAT_FAR
    if (c->is_fx) {
        PLAT_FAR(dryad_drive_block)(out_l, n, c->out_pre, c->out_bias, c->out_dc, c->out_fold, c->out_comp, 0.48f);
        if (out_r) PLAT_FAR(dryad_drive_block)(out_r, n, c->out_pre, -c->out_bias, -c->out_dc, c->out_fold, c->out_comp, 0.48f);
    } else {
        PLAT_FAR(dryad_drive_block)(out_l, n, c->out_pre, c->out_bias, c->out_dc, c->out_fold, c->out_comp, 0.80f);
    }
#else
    if (c->is_fx) {
        dryad_drive_block(out_l, n, c->out_pre, c->out_bias, c->out_dc, c->out_fold, c->out_comp, 0.48f);
        if (out_r) dryad_drive_block(out_r, n, c->out_pre, -c->out_bias, -c->out_dc, c->out_fold, c->out_comp, 0.48f);
    } else {
        dryad_drive_block(out_l, n, c->out_pre, c->out_bias, c->out_dc, c->out_fold, c->out_comp, 0.80f);
    }
#endif

    /* Once-per-call NaN/Inf state guard */
    for (b = 0; b < nb; b++) {
        if (!dryad_is_finite(c->bodies[b].prev_y) || !dryad_is_finite(c->bodies[b].sv_ic1)) bad = 1;
    }
    if (bad) {
        dryad_clear_bodies(c->bodies, c->d_buf, nb);
        *c->snap_pitch = 1u;
    }
}
#endif

static inline void dryad_render_osc(dryad_t *d, float *out, uint32_t n, float sr)
{
    dryad_render_core(d, 0, 0, out, 0, n, sr, 0);
}

static inline void dryad_render_fx(dryad_t *d, const float *in_l, const float *in_r,
                                   float *out_l, float *out_r, uint32_t n, float sr)
{
    dryad_render_core(d, in_l, in_r, out_l, out_r, n, sr, 1);
}
