/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#include "fx.h"
#include "plat.h"
#include "fastmath.h"
#include "clouds_reverb.h"
#include "cloudy_fx.h"
#define OSC_DRYAD_EXTERN
#include "osc_dryad.h"
#include "osc_tryad.h"
#include "fx_sap.h"

fx_viz_t g_fviz;

/* Shared 96 KB Core-2 workspace for Send Bus A (Beady / Cloudy / Tape Delay / Ping Pong / Sap / Tryad) */
#define FXA_DLY_LEN 24000u /* 0.544 s stereo int16 delay line (96,000 B total) */
#define FXA_GR_MAX  8

typedef union {
    uint8_t      raw[96000u];
    struct {
        int16_t  l[FXA_DLY_LEN];
        int16_t  r[FXA_DLY_LEN];
    } dly;
    sap_state_t  sap;
    tryad_t      tryad;
} fxa_mem_t;

static fxa_mem_t       fxa_mem __attribute__((aligned(16)));
static clouds_reverb_t fxb_rev;

/* Send Bus A runtime state */
static uint8_t  fxa_last_algo = 255u;
static uint8_t  fxa_last_sub  = 255u;
static uint32_t fxa_wr;
static float    fxa_rd_l, fxa_rd_r;
static float    fxa_wow_ph;
static float    fxa_lp_l, fxa_lp_r;
static float    fxa_sm_time;
static fx_bd_grain_t bd_gr[FXA_GR_MAX];
static int      bd_last_grain;
static float    bd_spawn_acc;
static uint32_t bd_rng = 0xB3AD5001u;

/* Master Bus state (analog drive circuits + sidechain compressor) */
static float mst_prev_l, mst_prev_r;
static float mst_sc_hp_x, mst_sc_hp_y;
static float mst_env;
static float mst_gr_smooth;
static float mst_drv_lp_l, mst_drv_lp_r;
static float mst_drv_hf_l, mst_drv_hf_r;
static float mst_drv_dcx_l, mst_drv_dcy_l;
static float mst_drv_dcx_r, mst_drv_dcy_r;
static float mst_drv_sag;

static inline __attribute__((always_inline)) float fx_clamp(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

/* Division-free C1 cubic soft clipper (~3 FPU cycles vs ~22 cycles for fdiv.s Padé tanh!) */
static inline __attribute__((always_inline)) float fx_tanh(float x)
{
    if (x >= 1.5f) return 1.0f;
    if (x <= -1.5f) return -1.0f;
    return x * (1.0f - (4.0f / 27.0f) * x * x);
}

static inline __attribute__((always_inline)) float fx_rand01(uint32_t *s)
{
    uint32_t x = *s * 1664525u + 1013904223u;
    *s = x;
    return (float)(x >> 8) * (1.0f / 16777216.0f);
}

static inline __attribute__((always_inline)) float dly_read_i16(const int16_t *buf, float idx)
{
    while (idx < 0.0f) idx += (float)FXA_DLY_LEN;
    while (idx >= (float)FXA_DLY_LEN) idx -= (float)FXA_DLY_LEN;
    uint32_t i0 = (uint32_t)idx;
    uint32_t i1 = (i0 + 1u) < FXA_DLY_LEN ? (i0 + 1u) : 0u;
    float f = idx - (float)i0;
    float a = (float)buf[i0] * (1.0f / 32768.0f);
    float b = (float)buf[i1] * (1.0f / 32768.0f);
    return a + (b - a) * f;
}

static inline __attribute__((always_inline)) int16_t f_to_i16(float x)
{
    float s = fx_clamp(x, -1.0f, 1.0f) * 32767.0f;
    return (int16_t)s;
}

/* Core-2 scratch buffers kept OFF the 5 KB Core-2 stack! */
static float fx_wa_l[256], fx_wa_r[256];
static float fx_wb_l[256], fx_wb_r[256];
static float fx_in_m[256];

static inline __attribute__((always_inline)) float fx_finite(float x)
{
    if (!(x == x) || x > 8.0f || x < -8.0f) return 0.0f;
    return x;
}

void fx_init(void)
{
    memset(&g_fviz, 0, sizeof(g_fviz));
    fx_reset();
}

void fx_reset(void)
{
    memset(&fxa_mem, 0, sizeof(fxa_mem));
    memset(fx_wa_l, 0, sizeof(fx_wa_l));
    memset(fx_wa_r, 0, sizeof(fx_wa_r));
    memset(fx_wb_l, 0, sizeof(fx_wb_l));
    memset(fx_wb_r, 0, sizeof(fx_wb_r));
    clouds_reverb_init(&fxb_rev);
    fxa_last_algo = 255u;
    fxa_last_sub = 255u;
    fxa_wr = 0u;
    fxa_rd_l = fxa_rd_r = 0.0f;
    fxa_lp_l = fxa_lp_r = 0.0f;
    fxa_sm_time = 11025.0f;
    memset(bd_gr, 0, sizeof(bd_gr));
    bd_spawn_acc = 0.0f;
    mst_prev_l = mst_prev_r = 0.0f;
    mst_sc_hp_x = mst_sc_hp_y = 0.0f;
    mst_env = 0.0f;
    mst_gr_smooth = 1.0f;
    mst_drv_lp_l = mst_drv_lp_r = 0.0f;
    mst_drv_hf_l = mst_drv_hf_r = 0.0f;
    mst_drv_dcx_l = mst_drv_dcy_l = 0.0f;
    mst_drv_dcx_r = mst_drv_dcy_r = 0.0f;
    mst_drv_sag = 0.0f;
    g_fviz.fx1_env = 0.0f;
    g_fviz.fx1_env_in = 0.0f;
    g_fviz.fx2_env = 0.0f;
    g_fviz.fx2_env_in = 0.0f;
    g_fviz.mst_in_peak = 0.0f;
    g_fviz.gr_db = 0.0f;
    g_fviz.gr_norm = 0.0f;
    bd_last_grain = 0;
}

const void *fx_sap_state_ptr(void)
{
    return (fxa_last_algo == FXA_SAP) ? (const void *)&fxa_mem.sap : 0;
}

const void *fx_cloudy_buf_ptr(void)
{
    return (fxa_last_algo == FXA_CLOUDY) ? (const void *)fxa_mem.raw : 0;
}

const fx_bd_grain_t *fx_beads_grains_ptr(int *out_count, int *out_last)
{
    if (out_count) *out_count = (fxa_last_algo == FXA_BEADY) ? FXA_GR_MAX : 0;
    if (out_last)  *out_last  = bd_last_grain;
    return bd_gr;
}

static void fxa_switch_algo(uint8_t algo, uint8_t sub)
{
    fxa_last_algo = algo;
    fxa_last_sub = sub;
    fxa_wr = 0u;
    fxa_lp_l = fxa_lp_r = 0.0f;
    memset(bd_gr, 0, sizeof(bd_gr));
    if (algo == FXA_CLOUDY) {
        int cm = (sub & 1u) ? CLOUDY_MODE_LOOP : CLOUDY_MODE_STRETCH;
        memset(fxa_mem.raw, 0, sizeof(fxa_mem.raw));
        cloudy_fx_init(fxa_mem.raw, sizeof(fxa_mem.raw), cm);
    } else if (algo == FXA_SAP) {
        memset(&fxa_mem.sap, 0, sizeof(fxa_mem.sap));
        sap_init(&fxa_mem.sap, 0x53415001u);
    } else if (algo == FXA_TRYAD) {
        memset(&fxa_mem.tryad, 0, sizeof(fxa_mem.tryad));
        tryad_init(&fxa_mem.tryad, 0x54525946u);
    } else {
        memset(&fxa_mem.dly, 0, sizeof(fxa_mem.dly));
    }
}

static inline __attribute__((always_inline)) float master_drive_ch(
    float x, uint8_t curve, float drv01, float gain, float inv_comp,
    float sag, float hf_c, float *lp, float *hf, float *dcx, float *dcy)
{
    /* Track low-end (~110 Hz) for bass warmth / head-bump / fuzz tight-lows */
    *lp += 0.016f * (x - *lp);
    if (curve == MDRV_WARM) {
        /* Neve/Console Transformer: lush low-shelf weight, clean silky highs, gentle soft knee */
        float pre = (x + (*lp) * (0.75f * drv01)) * (1.0f + drv01 * 2.6f);
        float y = fx_tanh(pre * 0.72f) * 1.32f;
        return y * inv_comp;
    } else if (curve == MDRV_TAPE) {
        /* Reel-to-Reel Tape: bass head-bump -> hot magnetic saturation -> dynamic HF self-erasure glue */
        float pre = (x + (*lp) * (0.45f * drv01)) * (gain * 0.85f);
        float sat = fx_tanh(pre);
        *hf += hf_c * (sat - *hf);
        return (*hf) * inv_comp * 1.08f;
    } else if (curve == MDRV_TUBE) {
        /* Cranked Asymmetric Class-A Triode: strong 2nd-harmonic bias + dynamic cathode sag + DC block */
        float bias = drv01 * (0.42f + 0.55f * sag);
        float s = x * (gain * 1.05f) + bias;
        float y = (s >= 0.0f) ? (fx_tanh(s * 1.35f) * 0.82f) : (fx_tanh(s * 0.75f) * 1.18f);
        float dc = y - (*dcx) + 0.994f * (*dcy);
        *dcx = y;
        *dcy = dc;
        return dc * inv_comp * 1.12f;
    } else {
        /* HARD: Tight-lows pre-push -> high-gain brickwall diode clip + gritty wave-edge */
        float pre = (x - (*lp) * (0.52f * drv01)) * (gain * 2.4f);
        float c = fx_clamp(pre, -1.0f, 1.0f);
        float edge = fx_clamp(pre - c, -0.6f, 0.6f);
        c = fx_clamp(c - edge * (0.28f * drv01), -1.0f, 1.0f);
        return c * inv_comp * 1.12f;
    }
}

static PLAT_RAM_CODE __attribute__((noinline)) void fx_tape_dly_ram(
    const float *__restrict send_a_l, const float *__restrict send_a_r,
    float *__restrict wa_l, float *__restrict wa_r, uint32_t n,
    float target_samp, float fb, float tone_c, float sat, float inv_sat,
    float w_r_mul, float wow, int freeze)
{
    uint32_t i, wr = fxa_wr;
    float sm_t = fxa_sm_time, wph = fxa_wow_ph, lpl = fxa_lp_l, lpr = fxa_lp_r;
    int16_t *__restrict dl_buf = fxa_mem.dly.l;
    int16_t *__restrict dr_buf = fxa_mem.dly.r;
    for (i = 0; i < n; i++) {
        sm_t += 0.002f * (target_samp - sm_t);
        wph += 1.8f * (1.0f / 44100.0f);
        if (wph >= 1.0f) wph -= 1.0f;
        float w_tri = 1.0f - 4.0f * fm_fabsf(wph - 0.5f);
        float mod = w_tri * wow * 28.0f;
        float rd_l = (float)wr - sm_t + mod;
        float rd_r = (float)wr - sm_t * w_r_mul - mod;
        float dl = dly_read_i16(dl_buf, rd_l);
        float dr = dly_read_i16(dr_buf, rd_r);
        lpl += tone_c * (dl - lpl);
        lpr += tone_c * (dr - lpr);
        wa_l[i] = lpl;
        wa_r[i] = lpr;
        if (!freeze) {
            float wl = fx_tanh((send_a_l[i] + lpl * fb) * sat) * inv_sat;
            float wr_s = fx_tanh((send_a_r[i] + lpr * fb) * sat) * inv_sat;
            dl_buf[wr] = f_to_i16(wl);
            dr_buf[wr] = f_to_i16(wr_s);
        }
        if (++wr >= FXA_DLY_LEN) wr = 0u;
    }
    fxa_wr = wr;
    fxa_sm_time = sm_t;
    fxa_wow_ph = wph;
    fxa_lp_l = lpl;
    fxa_lp_r = lpr;
}

static PLAT_RAM_CODE __attribute__((noinline)) void fx_ping_pong_ram(
    const float *__restrict send_a_l, const float *__restrict send_a_r,
    float *__restrict wa_l, float *__restrict wa_r, uint32_t n,
    float target, float fb, float lp_c, float sp_r)
{
    uint32_t i, wr = fxa_wr;
    float sm_t = fxa_sm_time, lpl = fxa_lp_l, lpr = fxa_lp_r;
    int16_t *__restrict dl_buf = fxa_mem.dly.l;
    int16_t *__restrict dr_buf = fxa_mem.dly.r;
    for (i = 0; i < n; i++) {
        sm_t += 0.004f * (target - sm_t);
        float dl = dly_read_i16(dl_buf, (float)wr - sm_t);
        float dr = dly_read_i16(dr_buf, (float)wr - sm_t * sp_r);
        lpl += lp_c * (dl - lpl);
        lpr += lp_c * (dr - lpr);
        wa_l[i] = lpl;
        wa_r[i] = lpr;
        float in_m = 0.5f * (send_a_l[i] + send_a_r[i]);
        dl_buf[wr] = f_to_i16(fx_tanh(in_m + lpr * fb));
        dr_buf[wr] = f_to_i16(fx_tanh(lpl * fb));
        if (++wr >= FXA_DLY_LEN) wr = 0u;
    }
    fxa_wr = wr;
    fxa_sm_time = sm_t;
    fxa_lp_l = lpl;
    fxa_lp_r = lpr;
}

static PLAT_RAM_CODE __attribute__((noinline)) void fx_beady_ram(
    const float *__restrict send_a_l, const float *__restrict send_a_r,
    float *__restrict wa_l, float *__restrict wa_r, uint32_t n,
    float time_samp, float gr_len, float gr_inv_len, float fb, float pitch_inc, float spawn_inc)
{
    uint32_t i, wr = fxa_wr;
    int16_t *__restrict d_buf = fxa_mem.dly.l;
    for (i = 0; i < n; i++) {
        bd_spawn_acc += spawn_inc;
        if (bd_spawn_acc >= 1.0f) {
            bd_spawn_acc -= 1.0f;
            int g;
            for (g = 0; g < FXA_GR_MAX; g++) {
                if (bd_gr[g].len <= 1.0f || bd_gr[g].age >= bd_gr[g].len) {
                    float jit = (fx_rand01(&bd_rng) - 0.5f) * 1400.0f;
                    bd_gr[g].pos = (float)wr - time_samp + jit;
                    bd_gr[g].inc = pitch_inc;
                    bd_gr[g].age = 0.0f;
                    bd_gr[g].len = gr_len;
                    bd_gr[g].inv_len = gr_inv_len;
                    bd_gr[g].pan = fx_rand01(&bd_rng);
                    bd_last_grain = g;
                    break;
                }
            }
        }
        float al = 0.0f, ar = 0.0f;
        int g;
        for (g = 0; g < FXA_GR_MAX; g++) {
            if (bd_gr[g].len > 1.0f && bd_gr[g].age < bd_gr[g].len) {
                float u = bd_gr[g].age * bd_gr[g].inv_len;
                float w = 4.0f * u * (1.0f - u);
                float s = dly_read_i16(d_buf, bd_gr[g].pos) * w;
                al += s * (1.0f - bd_gr[g].pan);
                ar += s * bd_gr[g].pan;
                bd_gr[g].pos += bd_gr[g].inc;
                bd_gr[g].age += 1.0f;
            }
        }
        wa_l[i] = fx_tanh(al * 0.75f);
        wa_r[i] = fx_tanh(ar * 0.75f);
        float in_m = 0.5f * (send_a_l[i] + send_a_r[i]) + 0.5f * (wa_l[i] + wa_r[i]) * fb;
        d_buf[wr] = f_to_i16(fx_tanh(in_m));
        if (++wr >= FXA_DLY_LEN) wr = 0u;
    }
    fxa_wr = wr;
}

static PLAT_RAM_CODE __attribute__((noinline)) void fx_master_ram(
    const float *__restrict dry_l, const float *__restrict dry_r,
    const float *__restrict wa_l, const float *__restrict wa_r,
    const float *__restrict wb_l, const float *__restrict wb_r,
    const float *__restrict sc_mono,
    float *__restrict out_l, float *__restrict out_r, uint32_t n,
    float ret_a, float ret_b, int do_drv, uint8_t dcurve,
    float mst_drv, float drv_gain, float drv_inv_comp,
    int do_comp, uint8_t sc_src, float atk_coef, float rel_coef,
    float sc_thr_lin, float inv_sc_thr, float exp_p, float comp_mix, float makeup,
    float *out_in_pk, float *out_min_gr)
{
    uint32_t i;
    float in_pk = 0.0f, min_gr = 1.0f, cur_gr = 1.0f;
    float env = mst_env, hp_x = mst_sc_hp_x, hp_y = mst_sc_hp_y;
    float dlpl = mst_drv_lp_l, dlpr = mst_drv_lp_r;
    float dhfl = mst_drv_hf_l, dhfr = mst_drv_hf_r;
    float ddcxl = mst_drv_dcx_l, ddcyl = mst_drv_dcy_l;
    float ddcxr = mst_drv_dcx_r, ddcyr = mst_drv_dcy_r;
    float dsag = mst_drv_sag;
    /* Tape dynamic HF self-erasure cutoff: open (~12 kHz) at low drive -> warm ~2.8 kHz glue at 100% */
    float hf_c = 0.78f - 0.56f * mst_drv;
    if (hf_c < 0.16f) hf_c = 0.16f;
    for (i = 0; i < n; i++) {
        float ml = fx_finite(dry_l[i]) + wa_l[i] * ret_a + wb_l[i] * ret_b;
        float mr = fx_finite(dry_r[i]) + wa_r[i] * ret_a + wb_r[i] * ret_b;

        if (do_drv) {
            float am = 0.5f * (fm_fabsf(ml) + fm_fabsf(mr));
            dsag += (am > dsag ? 0.018f : 0.0012f) * (am - dsag);
            ml = master_drive_ch(ml, dcurve, mst_drv, drv_gain, drv_inv_comp, dsag, hf_c, &dlpl, &dhfl, &ddcxl, &ddcyl);
            mr = master_drive_ch(mr, dcurve, mst_drv, drv_gain, drv_inv_comp, dsag, hf_c, &dlpr, &dhfr, &ddcxr, &ddcyr);
        }
        float pk = fm_fabsf(ml) > fm_fabsf(mr) ? fm_fabsf(ml) : fm_fabsf(mr);
        if (pk > in_pk) in_pk = pk;

        if (do_comp) {
            float sc_in;
            if (sc_src == SC_HPF) {
                float m = 0.5f * (ml + mr);
                float hp = 0.96f * (hp_y + m - hp_x);
                hp_x = m; hp_y = hp;
                sc_in = fm_fabsf(hp);
            } else {
                sc_in = fm_fabsf(fx_finite(sc_mono[i])) * 1.35f;
            }
            if (sc_in > env)
                env = sc_in + atk_coef * (env - sc_in);
            else
                env = sc_in + rel_coef * (env - sc_in);

            if ((i & 7u) == 0u) {
                float gr = 1.0f;
                if (env > sc_thr_lin && env > 1e-5f) {
                    float over = env * inv_sc_thr;
                    gr = fm_exp2f(fm_log2f(over) * exp_p);
                }
                cur_gr = fx_clamp(gr, 0.0625f, 1.0f);
                if (cur_gr < min_gr) min_gr = cur_gr;
            }
            float g_eff = (1.0f - comp_mix) + comp_mix * (cur_gr * makeup);
            ml *= g_eff;
            mr *= g_eff;
        }

        out_l[i] = fx_tanh(fx_finite(ml));
        out_r[i] = fx_tanh(fx_finite(mr));
    }
    mst_env = fx_finite(env);
    mst_sc_hp_x = fx_finite(hp_x);
    mst_sc_hp_y = fx_finite(hp_y);
    mst_drv_lp_l = fx_finite(dlpl); mst_drv_lp_r = fx_finite(dlpr);
    mst_drv_hf_l = fx_finite(dhfl); mst_drv_hf_r = fx_finite(dhfr);
    mst_drv_dcx_l = fx_finite(ddcxl); mst_drv_dcy_l = fx_finite(ddcyl);
    mst_drv_dcx_r = fx_finite(ddcxr); mst_drv_dcy_r = fx_finite(ddcyr);
    mst_drv_sag = fx_finite(dsag);
    *out_in_pk = in_pk;
    *out_min_gr = min_gr;
}

void fx_process_block(const fx_cfg_t *cfg, uint16_t tempo_bpm,
                      const float *dry_l, const float *dry_r,
                      const float *send_a_l, const float *send_a_r,
                      const float *send_b_l, const float *send_b_r,
                      const float *sc_mono,
                      float *out_l, float *out_r, uint32_t n)
{
    uint32_t i;
    float *wa_l = fx_wa_l, *wa_r = fx_wa_r;
    float *wb_l = fx_wb_l, *wb_r = fx_wb_r;
    if (n > 256u) n = 256u;
    if (tempo_bpm < 40u) tempo_bpm = 120u;

    /* ---------------- 1. Send Bus A (FX1) ---------------- */
    if (cfg->fx1_algo != fxa_last_algo ||
        (cfg->fx1_algo == FXA_CLOUDY && (cfg->fx1_sub & 1u) != (fxa_last_sub & 1u))) {
        fxa_switch_algo(cfg->fx1_algo, cfg->fx1_sub);
    }

    float k0 = (float)cfg->fx1_k[0] * 0.01f;
    float k1 = (float)cfg->fx1_k[1] * 0.01f;
    float k2 = (float)cfg->fx1_k[2] * 0.01f;
    float k3 = (float)cfg->fx1_k[3] * 0.01f;
    float ret_a = cfg->fx1_muted ? 0.0f : (float)cfg->fx1_ret * 0.01f;
    float env_a = 0.0f;
    float env_a_in = 0.0f;
    for (i = 0; i < n; i++) {
        float ain = fm_fabsf(send_a_l[i]) + fm_fabsf(send_a_r[i]);
        if (ain > env_a_in) env_a_in = ain;
    }
    int fxa_idle = (env_a_in < 1e-5f && g_fviz.fx1_env < 1e-4f &&
                    (cfg->fx1_algo == FXA_TAPE_DLY || cfg->fx1_algo == FXA_PING_PONG || cfg->fx1_algo == FXA_BEADY) &&
                    !(cfg->fx1_algo == FXA_TAPE_DLY && cfg->fx1_p2[2] >= 50u));

    if (fxa_idle) {
        memset(wa_l, 0, n * sizeof(float));
        memset(wa_r, 0, n * sizeof(float));
    } else if (cfg->fx1_algo == FXA_TAPE_DLY) {
        /* Stereo Tape Delay with Page 2 Varispeed SPEED, WIDTH, FREEZE, WOW (runs in SRAM!) */
        float bpm_s = 60.0f / (float)tempo_bpm;
        float speed = 0.25f + ((float)cfg->fx1_p2[0] * 0.01f) * 1.75f;
        if (cfg->fx1_p2[0] >= 46u && cfg->fx1_p2[0] <= 54u) speed = 1.0f;
        float width = (float)cfg->fx1_p2[1] * 0.01f;
        int   freeze = cfg->fx1_p2[2] >= 50u;
        float wow = (float)cfg->fx1_p2[3] * 0.01f;
        float target_samp = fx_clamp((0.04f + k0 * k0 * bpm_s * 1.0f) * 44100.0f / speed, 80.0f, (float)(FXA_DLY_LEN - 64u));
        float fb = freeze ? 0.995f : (k1 * 0.94f);
        float tone_c = 0.08f + k2 * 0.78f;
        float sat = 1.0f + k3 * 2.5f;
        float inv_sat = 1.0f / (0.6f + 0.4f * sat);
        float w_r_mul = 1.0f - width * 0.08f;
        PLAT_FAR(fx_tape_dly_ram)(send_a_l, send_a_r, wa_l, wa_r, n, target_samp, fb, tone_c, sat, inv_sat, w_r_mul, wow, freeze);
    } else if (cfg->fx1_algo == FXA_PING_PONG) {
        static const float pp_divs[6] = { 0.125f, 0.25f, 0.375f, 0.5f, 0.75f, 1.0f };
        int di = (int)(k0 * 5.99f);
        float bpm_s = 60.0f / (float)tempo_bpm;
        float target = fx_clamp(bpm_s * pp_divs[di] * 44100.0f, 128.0f, (float)(FXA_DLY_LEN - 32u));
        float fb = k1 * 0.90f;
        float lp_c = 0.10f + k2 * 0.80f;
        float spread = 0.5f + k3 * 0.5f;
        float sp_r = 0.5f + 0.5f * spread;
        PLAT_FAR(fx_ping_pong_ram)(send_a_l, send_a_r, wa_l, wa_r, n, target, fb, lp_c, sp_r);
    } else if (cfg->fx1_algo == FXA_BEADY) {
        /* Granular Beads Send Bus (runs in SRAM, precomputed inv_len, zero fdiv.s!) */
        float time_samp = 400.0f + k0 * (float)(FXA_DLY_LEN - 1024u);
        float gr_len = 900.0f + k1 * 6800.0f;
        float gr_inv_len = 1.0f / gr_len;
        float dens_hz = 2.0f + k2 * 36.0f;
        float fb = k3 * 0.78f;
        float pitch_inc = (cfg->fx1_sub == 1u) ? 2.0f : ((cfg->fx1_sub == 2u) ? 0.5f : 1.0f);
        float spawn_inc = dens_hz * (1.0f / 44100.0f);
        PLAT_FAR(fx_beady_ram)(send_a_l, send_a_r, wa_l, wa_r, n, time_samp, gr_len, gr_inv_len, fb, pitch_inc, spawn_inc);
    } else if (cfg->fx1_algo == FXA_CLOUDY) {
        for (i = 0; i < n; i++) fx_in_m[i] = 0.5f * (send_a_l[i] + send_a_r[i]);
        cloudy_params_t cp;
        memset(&cp, 0, sizeof(cp));
        cp.mode     = (cfg->fx1_sub & 1u) ? CLOUDY_MODE_LOOP : CLOUDY_MODE_STRETCH;
        cp.position = k0;
        cp.size     = k1;
        cp.texture  = k2;
        cp.k3       = k3 * 0.85f;
        cp.pitch_st = 0.0f;
        cp.smear    = 0.45f;
        cp.stereo   = 0.75f;
        cloudy_fx_process_block(fxa_mem.raw, &cp, fx_in_m, wa_l, wa_r, n);
    } else if (cfg->fx1_algo == FXA_SAP) {
        sap_process_chunk(&fxa_mem.sap, (uint8_t)(cfg->fx1_sub % 5u),
                          send_a_l, send_a_r, wa_l, wa_r, n, k0, k1, k2, k3);
    } else {
        /* FXA_TRYAD: 3 coupled resonators as Send A effect! */
        tryad_set_params(&fxa_mem.tryad, k0, k1, k2, k3, 0.35f, (float)(cfg->fx1_sub % 5u) * 0.25f);
        tryad_render_fx(&fxa_mem.tryad, send_a_l, send_a_r, wa_l, wa_r, n, 44100.0f);
    }

    if (!fxa_idle) {
        for (i = 0; i < n; i++) {
            wa_l[i] = fx_finite(wa_l[i]);
            wa_r[i] = fx_finite(wa_r[i]);
            float a = fm_fabsf(wa_l[i]) + fm_fabsf(wa_r[i]);
            if (a > env_a) env_a = a;
        }
    }
    fxa_lp_l = fx_finite(fxa_lp_l);
    fxa_lp_r = fx_finite(fxa_lp_r);
    g_fviz.fx1_env = env_a > g_fviz.fx1_env ? env_a : g_fviz.fx1_env * 0.90f;
    g_fviz.fx1_env_in = env_a_in > g_fviz.fx1_env_in ? env_a_in : g_fviz.fx1_env_in * 0.88f;
    g_fviz.fx1_phase += (float)n * (1.0f / 44100.0f);

    /* ---------------- 2. Send Bus B (FX2 Stereo Reverb) ---------------- */
    float r_dec  = (float)cfg->fx2_k[0] * 0.01f;
    float r_damp = (float)cfg->fx2_k[1] * 0.01f;
    float r_diff = (float)cfg->fx2_k[2] * 0.01f;
    float r_tone = (float)cfg->fx2_k[3] * 0.01f;
    float ret_b  = cfg->fx2_muted ? 0.0f : (float)cfg->fx2_ret * 0.01f;

    float rev_time = 0.25f + r_dec * 0.72f;
    float rev_lp   = 0.15f + (1.0f - r_damp) * 0.78f;
    float rev_diff = 0.35f + r_diff * 0.55f;
    if (cfg->fx2_algo == FXB_ROOM) { rev_time *= 0.62f; }
    else if (cfg->fx2_algo == FXB_DARK) { rev_lp *= 0.55f; rev_time = fx_clamp(rev_time * 1.08f, 0.2f, 0.97f); }
    else if (cfg->fx2_algo == FXB_HALL) { rev_time = fx_clamp(rev_time * 1.06f, 0.2f, 0.96f); }
    (void)r_tone;

    float env_b_in = 0.0f;
    for (i = 0; i < n; i++) {
        wb_l[i] = fx_finite(send_b_l[i]);
        wb_r[i] = fx_finite(send_b_r[i]);
        float bin = fm_fabsf(wb_l[i]) + fm_fabsf(wb_r[i]);
        if (bin > env_b_in) env_b_in = bin;
    }
    float env_b = 0.0f;
    if (env_b_in >= 1e-5f || g_fviz.fx2_env >= 1e-4f) {
        clouds_reverb_set(&fxb_rev, 1.0f, rev_time, rev_diff, rev_lp, 0.70f);
        PLAT_FAR(clouds_reverb_process_block)(&fxb_rev, wb_l, wb_r, n);
        for (i = 0; i < n; i++) {
            wb_l[i] = fx_finite(wb_l[i]);
            wb_r[i] = fx_finite(wb_r[i]);
            float a = fm_fabsf(wb_l[i]) + fm_fabsf(wb_r[i]);
            if (a > env_b) env_b = a;
        }
    } else {
        memset(wb_l, 0, n * sizeof(float));
        memset(wb_r, 0, n * sizeof(float));
    }
    g_fviz.fx2_env = env_b > g_fviz.fx2_env ? env_b : g_fviz.fx2_env * 0.90f;
    g_fviz.fx2_env_in = env_b_in > g_fviz.fx2_env_in ? env_b_in : g_fviz.fx2_env_in * 0.88f;

    /* ---------------- 3. Master Bus: Analog Drive + Sidechain Comp (runs in SRAM!) ---------------- */
    float mst_drv = cfg->mst_bypass ? 0.0f : (float)cfg->mst_drive * 0.01f;
    float drv_gain = 1.0f + mst_drv * mst_drv * 9.5f;
    float drv_inv_comp = 1.0f / (1.0f + mst_drv * 0.58f);
    float sc_thr_db = -36.0f * ((float)cfg->mst_thresh * 0.01f);
    float sc_thr_lin = fm_exp2f(sc_thr_db * (1.0f / 6.0206f));
    float inv_sc_thr = 1.0f / (sc_thr_lin > 1e-4f ? sc_thr_lin : 1e-4f);
    float rel_s = 0.025f + ((float)cfg->mst_rel * 0.01f) * ((float)cfg->mst_rel * 0.01f) * 0.42f;
    float rel_coef = 1.0f - (1.0f / (rel_s * 44100.0f));
    float atk_coef = 1.0f - (1.0f / (0.0018f * 44100.0f));
    float ratio = 4.0f + ((float)cfg->mst_rel * 0.01f) * 4.0f;
    float exp_p = (1.0f / ratio) - 1.0f;
    float comp_mix = (cfg->mst_bypass || cfg->mst_sc_src == SC_OFF) ? 0.0f : (float)cfg->mst_mix * 0.01f;
    float makeup = 1.0f + ((float)cfg->mst_thresh * 0.01f) * 0.55f * comp_mix;
    float in_pk = 0.0f;
    float min_gr = 1.0f;
    int do_drv = (mst_drv > 0.01f);
    int do_comp = (comp_mix > 0.005f);

    PLAT_FAR(fx_master_ram)(dry_l, dry_r, wa_l, wa_r, wb_l, wb_r, sc_mono, out_l, out_r, n,
                            ret_a, ret_b, do_drv, cfg->mst_drv_type, mst_drv, drv_gain, drv_inv_comp,
                            do_comp, cfg->mst_sc_src, atk_coef, rel_coef, sc_thr_lin, inv_sc_thr,
                            exp_p, comp_mix, makeup, &in_pk, &min_gr);

    mst_prev_l = out_l[n - 1u];
    mst_prev_r = out_r[n - 1u];
    mst_gr_smooth = min_gr < mst_gr_smooth ? min_gr : (mst_gr_smooth + 0.15f * (1.0f - mst_gr_smooth));
    g_fviz.mst_in_peak = in_pk > g_fviz.mst_in_peak ? in_pk : g_fviz.mst_in_peak * 0.88f;
    g_fviz.gr_db = (mst_gr_smooth < 0.999f) ? (6.0206f * fm_log2f(fx_clamp(mst_gr_smooth, 0.0625f, 1.0f))) : 0.0f;
    g_fviz.gr_norm = fx_clamp(-g_fviz.gr_db / 24.0f, 0.0f, 1.0f);
}
