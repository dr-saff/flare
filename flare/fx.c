/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project
 * Reuses Crescent's exact FX DSP engines (Tape Delay, Ping Pong, Beady, Cloudy Granular/Loop/Stretch,
 * SAP, Tryad, and Clouds Reverb) inside Flare's shared 96 KiB Core-2 Send-A workspace. */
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

/* Shared 120 KB Core-2 workspace for Send Bus A (matches Crescent's FX_GRAIN_BUF_LEN = 60000 / Clouds spec) */
#define FX_GRAIN_BUF_LEN   60000u  /* 120,000 B: 1.360 s mono Tape Delay / 0.680 s stereo Ping Pong / Clouds spec */
#define FX_PP_LEN          (FX_GRAIN_BUF_LEN / 2u)
#define FX_N_GRAINS        8
#define FX_DIFF_LEN        (113 + 162 + 241 + 399)
#define FX_GRAIN_RING_LEN  58080u  /* 116,160 B: 1.317 s @ 44.1k 16b, 2.634 s @ 22k 16b, 5.268 s @ 22k 8b u-law */

typedef struct {
    float pos;        /* fractional read position into ring buffer, in buffer samples */
    float pitch;      /* signed playback rate (>0 forward, <0 reverse, scaled to buffer rate) */
    float age;        /* 44.1 kHz samples rendered so far, 0..len */
    float len;        /* grain length in 44.1 kHz samples */
    float env_ph;     /* Beads GrainEnvelope stage phase (0..1) */
    float env_inc[3]; /* attack, sustain, release phase increments */
    float smooth;     /* Beads GrainEnvelope smoothness (0..1) */
    float pan_l;      /* stereo L amplitude */
    float pan_r;      /* stereo R amplitude */
    uint8_t stage;    /* 0=atk, 1=sus, 2=rel, 3=done */
    uint8_t rev;      /* 1 = reverse grain */
    uint8_t pad_[2];
} fx_grain_t;

typedef struct {
    int16_t    buf[FX_GRAIN_RING_LEN]; /* 116,160 B: 16-bit ring OR 116,160-byte 8-bit u-law ring */
    int16_t    diff_buf[FX_DIFF_LEN];  /* 1,830 B: 4-allpass diffuser */
    fx_grain_t grains[FX_N_GRAINS];    /* 384 B: 8 stereo-panned grains with Beads GrainEnvelope */
    uint16_t   diff_pos[4];
    uint32_t   write_pos;
    uint32_t   buf_cap;
    uint32_t   last_note_seq;
    float      next_spawn;
    float      gain;
    float      fb_l, fb_r;
    float      dc_x[2], dc_y[2];
    float      lp_fb[2];
    float      aa_in, aa_out[2];
    float      lim_env;
    float      delay_xfade;
    float      bd_back[2];
    float      bd_head_ph;
    float      bd_tap_ph;
    float      bd_wow_ph, bd_flut_ph;
    float      rw_phase[4];
    float      rw_from[4], rw_to[4];
    float      tone_lp[2];
    uint8_t    active_qual;
    uint8_t    half_phase;
    uint8_t    sunny_phase;
    uint8_t    pad_;
} fx_grain_mem_t;

typedef char fx_grain_mem_fits_[(sizeof(fx_grain_mem_t) <= sizeof(int16_t) * FX_GRAIN_BUF_LEN) ? 1 : -1];

typedef union {
    uint8_t        raw[FX_GRAIN_BUF_LEN * 2u];
    int16_t        grain_buf[FX_GRAIN_BUF_LEN];
    fx_grain_mem_t grain;
    sap_state_t    sap;
    tryad_t        tryad;
} fxa_mem_t;

static fxa_mem_t       fxa_mem __attribute__((aligned(16)));
static clouds_reverb_t fxb_rev;
static float           fxb_lc[2]; /* FX2 Reverb LO DAMP 1-pole HP state (Crescent exact) */

/* Send Bus A runtime state (Crescent exact Tape Delay / Ping Pong / Granular state) */
static uint8_t  fxa_last_algo = 255u;
static uint8_t  fxa_last_sub  = 255u;
static uint32_t fxa_grain_write;
static uint32_t fxa_rng = 0xB3AD5001u;
static uint32_t fxa_pp_write;
static float    fxa_pp_back;
static float    fxa_pp_lp[2];
static float    fxa_td_back, fxa_td_wow_ph, fxa_td_flut_ph;
static float    fxa_td_lp, fxa_td_hp, fxa_td_hiss_lp, fxa_td_drop_env;
static float    fxa_td_lp_r, fxa_td_hp_r;
static float    fxa_td_wp_frac, fxa_td_speed, fxa_td_prev_rec, fxa_td_frz_pos;
static uint32_t fxa_td_frz_base;
static uint8_t  fxa_td_was_frozen;
static fx_bd_grain_t bd_gr_viz[FX_N_GRAINS];
static int      bd_last_grain;
static volatile uint32_t fxa_note_seed_seq;
static volatile float    fxa_track_note = 60.0f;
static uint32_t fxa_awake_samples; /* keeps FX1 delay/granular lines running while audio is in-flight */
static uint32_t fxb_awake_samples; /* keeps FX2 reverb tank running after short percussive transients */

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
static float mst_drv_prev_l, mst_drv_prev_r;

static inline __attribute__((always_inline)) float fx_clamp(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

/* Division-free C1 cubic soft clipper (~3 FPU cycles, 0 fdiv) */
static inline __attribute__((always_inline)) float fx_tanh(float x)
{
    if (x >= 1.5f) return 1.0f;
    if (x <= -1.5f) return -1.0f;
    return x * (1.0f - (4.0f / 27.0f) * x * x);
}

/* Crescent's exact soft-clipper: unity slope at 0, C1 knee to +-1 at |x|=2.5 */
static inline __attribute__((always_inline)) float fx_soft_clip(float x)
{
    float ax = fm_fabsf(x);
    if (ax < 2.5f) return x * (1.0f - ax * (0.32f - 0.032f * ax));
    return (x > 0.0f) ? 1.0f : ((x < 0.0f) ? -1.0f : 0.0f);
}

static inline __attribute__((always_inline)) float fx_tape_sat(float x)
{
    return fx_soft_clip(x + 0.12f * x * x);
}

static inline __attribute__((always_inline)) float fx_fast_sin01(float ph)
{
    float t = ph * 2.0f - 1.0f;
    return -4.0f * t * (1.0f - fm_fabsf(t));
}

static inline __attribute__((always_inline)) float fx_randf_u32(uint32_t *rng)
{
    uint32_t x = *rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *rng = x;
    return (float)(x & 0xFFFFFFu) * (1.0f / 16777216.0f);
}

static inline __attribute__((always_inline)) float fx_finite(float x)
{
    if (!(x == x) || x > 8.0f || x < -8.0f) return 0.0f;
    return x;
}

/* ---------------- Exact Crescent Hybrid Time & Granular Unit Helpers ---------------- */
#define FX_SYNC_N 11
static const char *const FX_SYNC_NAMES[FX_SYNC_N] = {
    "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/4D", "1/2"
};
static const float FX_SYNC_QN[FX_SYNC_N] = {
    0.125f, 0.16667f, 0.25f, 0.33333f, 0.375f, 0.5f, 0.66667f, 0.75f, 1.0f, 1.5f, 2.0f
};

int fx_hybrid_is_sync(float k1) { return k1 < 0.495f; }

static int fx_hybrid_sync_idx(float k1)
{
    int i = (int)((1.0f - fx_clamp(k1 * (1.0f / 0.49f), 0.0f, 1.0f)) * (float)(FX_SYNC_N - 1) + 0.5f);
    return i < 0 ? 0 : (i >= FX_SYNC_N ? FX_SYNC_N - 1 : i);
}

const char *fx_hybrid_sync_name(float k1)
{
    return FX_SYNC_NAMES[fx_hybrid_sync_idx(k1)];
}

float fx_hybrid_time_s(float k1, float bpm, float min_s, float max_s)
{
    if (fx_hybrid_is_sync(k1)) {
        float t = FX_SYNC_QN[fx_hybrid_sync_idx(k1)] * 60.0f / (bpm > 20.0f ? bpm : 20.0f);
        return fx_clamp(t, 0.002f, max_s);
    }
    {
        float u = fx_clamp((k1 - 0.50f) * 2.0f, 0.0f, 1.0f);
        return min_s * fm_exp2f(u * fm_log2f(max_s / min_s));
    }
}

static inline float fx_pp_time_s(float k1, float bpm)
{
    return fx_hybrid_time_s(k1, bpm, 0.010f, (float)(FX_PP_LEN - 4u) / 44100.0f);
}

static inline float fx_td_time_s(float k1, float bpm)
{
    return fx_hybrid_time_s(k1, bpm, 0.025f, 1.000f);
}

float fx_td_drive(float k3)
{
    float d = fx_clamp(k3, 0.0f, 1.0f);
    return 1.0f + 11.0f * d * d; /* 1.0x (0 dB) .. 12.0x (+22 dB) */
}

static inline float fx_gm_rate_scale(uint8_t qual)
{
    if (qual == BEADY_QUAL_SUNNY) return 0.75f;
    if (qual == BEADY_QUAL_TAPE || qual == BEADY_QUAL_SCORCH) return 0.50f;
    return 1.0f;
}

float fx_beads_max_s(uint8_t qual)
{
    if (qual == BEADY_QUAL_SUNNY)  return (float)FX_GRAIN_RING_LEN / (44100.0f * 0.75f);
    if (qual == BEADY_QUAL_TAPE)   return (float)FX_GRAIN_RING_LEN / (44100.0f * 0.50f);
    if (qual == BEADY_QUAL_SCORCH) return (float)(FX_GRAIN_RING_LEN * 2u) / (44100.0f * 0.50f);
    return (float)FX_GRAIN_RING_LEN / 44100.0f;
}

static inline float fx_beads_time_s(float k1, float bpm, uint8_t qual)
{
    return fx_hybrid_time_s(k1, bpm, 0.010f, fx_beads_max_s(qual));
}

float fx_cloud_size_s(float k2)
{
    return 0.02f * fm_exp2f(fx_clamp(k2, 0.0f, 1.0f) * 5.75f); /* 20 ms .. ~1.07 s */
}

float fx_beads_size_s(float k2, int *is_rev)
{
    float norm;
    if (k2 < 0.333333f) {
        if (is_rev) *is_rev = 1;
        norm = 1.0f - (k2 * 3.0f);
    } else {
        if (is_rev) *is_rev = 0;
        norm = (k2 - 0.333333f) / (FX_BEADS_DELAY_K - 0.333333f);
    }
    norm = fx_clamp(norm, 0.0f, 1.0f);
    return 0.015f * fm_exp2f(norm * 6.1f); /* 15 ms .. ~1.03 s */
}

int fx_density_is_note(float k3) { return fm_fabsf(k3 - 0.5f) < 0.03f; }

float fx_density_hz(float k3)
{
    float d = fm_fabsf(k3 - 0.5f) * 2.0f;
    if (d < 0.06f) return 0.0f; /* NOTE detent at noon */
    return 0.5f * fm_exp2f((d - 0.06f) / 0.94f * 8.0f); /* 0.5 .. 128 Hz */
}

/* Core-2 scratch buffers kept OFF the 5 KiB Core-2 stack! */
static float fx_wa_l[256], fx_wa_r[256];
static float fx_wb_l[256], fx_wb_r[256];
static float fx_in_m[256];

void fx_note_seed(float note_f)
{
    fxa_note_seed_seq++;
    if (note_f >= 24.0f && note_f <= 108.0f) fxa_track_note = note_f;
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
    fxb_lc[0] = fxb_lc[1] = 0.0f;
    fxa_last_algo = 255u;
    fxa_last_sub = 255u;
    fxa_grain_write = 0u;
    fxa_pp_write = 0u;
    fxa_pp_back = 11025.0f;
    fxa_pp_lp[0] = fxa_pp_lp[1] = 0.0f;
    fxa_td_back = 11025.0f;
    fxa_td_wow_ph = fxa_td_flut_ph = 0.0f;
    fxa_td_lp = fxa_td_hp = fxa_td_hiss_lp = 0.0f;
    fxa_td_lp_r = fxa_td_hp_r = 0.0f;
    fxa_td_drop_env = 1.0f;
    fxa_td_wp_frac = 0.0f;
    fxa_td_speed = 1.0f;
    fxa_td_prev_rec = 0.0f;
    fxa_td_frz_pos = 0.0f;
    fxa_td_frz_base = 0u;
    fxa_td_was_frozen = 0u;
    memset(bd_gr_viz, 0, sizeof(bd_gr_viz));
    bd_last_grain = 0;
    mst_prev_l = mst_prev_r = 0.0f;
    mst_sc_hp_x = mst_sc_hp_y = 0.0f;
    mst_env = 0.0f;
    mst_gr_smooth = 1.0f;
    mst_drv_lp_l = mst_drv_lp_r = 0.0f;
    mst_drv_hf_l = mst_drv_hf_r = 0.0f;
    mst_drv_dcx_l = mst_drv_dcy_l = 0.0f;
    mst_drv_dcx_r = mst_drv_dcy_r = 0.0f;
    mst_drv_sag = 0.0f;
    mst_drv_prev_l = mst_drv_prev_r = 0.0f;
    g_fviz.fx1_env = 0.0f;
    g_fviz.fx1_env_in = 0.0f;
    g_fviz.fx2_env = 0.0f;
    g_fviz.fx2_env_in = 0.0f;
    fxa_awake_samples = 0u;
    fxb_awake_samples = 0u;
    g_fviz.mst_in_peak = 0.0f;
    g_fviz.gr_db = 0.0f;
    g_fviz.gr_norm = 0.0f;
}

const void *fx_sap_state_ptr(void)
{
    return (fxa_last_algo == FXA_SAP) ? (const void *)&fxa_mem.sap : 0;
}

const void *fx_cloudy_buf_ptr(void)
{
    return (fxa_last_algo == FXA_CLOUDY && (fxa_last_sub == CLD_SUB_LOOP || fxa_last_sub == CLD_SUB_STRETCH))
         ? (const void *)fxa_mem.raw : 0;
}

const fx_bd_grain_t *fx_beads_grains_ptr(int *out_count, int *out_last)
{
    int active = (fxa_last_algo == FXA_BEADY) || (fxa_last_algo == FXA_CLOUDY && fxa_last_sub == CLD_SUB_GRAN);
    if (out_count) *out_count = active ? FX_N_GRAINS : 0;
    if (out_last)  *out_last  = bd_last_grain;
    return bd_gr_viz;
}

/* ---------------- Exact Crescent Granular / Beady Engine (94.6 KiB inside fxa_mem) ---------------- */
static int8_t fx_ulaw_enc(float x)
{
    float ax = x < 0.0f ? -x : x;
    float y;
    int32_t q;
    if (ax > 1.0f) ax = 1.0f;
    y = (ax * 16.0f) / (1.0f + 15.0f * ax);
    q = (int32_t)(y * 127.0f + 0.5f);
    if (q > 127) q = 127;
    return (int8_t)(x < 0.0f ? -q : q);
}

static const uint16_t FX_ULAW_DEC[128] = {
        0,    16,    33,    49,    66,    84,   101,   119,   137,   155,   174,   193,   212,   232,   252,   272,
      293,   313,   335,   356,   378,   401,   424,   447,   470,   494,   519,   544,   569,   595,   621,   648,
      676,   704,   732,   761,   791,   821,   852,   883,   915,   948,   982,  1016,  1051,  1087,  1123,  1161,
     1199,  1238,  1278,  1319,  1361,  1404,  1448,  1493,  1539,  1587,  1636,  1685,  1737,  1789,  1844,  1899,
     1956,  2015,  2075,  2138,  2202,  2268,  2336,  2406,  2478,  2553,  2630,  2710,  2792,  2877,  2965,  3056,
     3151,  3249,  3350,  3456,  3565,  3679,  3798,  3921,  4050,  4184,  4324,  4470,  4624,  4784,  4952,  5128,
     5314,  5508,  5714,  5930,  6159,  6401,  6658,  6930,  7220,  7529,  7858,  8211,  8589,  8996,  9436,  9910,
    10426, 10987, 11601, 12274, 13017, 13840, 14758, 15787, 16948, 18271, 19790, 21553, 23623, 26088, 29075, 32767
};

static inline int32_t fx_ulaw_i16(int8_t q)
{
    int32_t v = (int32_t)FX_ULAW_DEC[(q < 0 ? -q : q) & 127];
    return q < 0 ? -v : v;
}

static inline float fx_gm_read_raw(const fx_grain_mem_t *__restrict gm, int32_t cap, float fcap,
                                   float fwp, float back, int is_ulaw)
{
    float rp = fwp - back;
    int32_t i0, i1;
    float frac;
    if (rp < 0.0f) rp += fcap;
    i0 = (int32_t)rp;
    if (i0 >= cap) i0 = 0;
    frac = rp - (float)i0;
    i1 = i0 + 1;
    if (i1 >= cap) i1 = 0;
    if (is_ulaw) {
        const int8_t *b8 = (const int8_t *)(const void *)gm->buf;
        int32_t s0 = fx_ulaw_i16(b8[i0]);
        int32_t s1 = fx_ulaw_i16(b8[i1]);
        return (float)s0 + (float)(s1 - s0) * frac;
    } else {
        int32_t s0 = gm->buf[i0];
        int32_t s1 = gm->buf[i1];
        return (float)s0 + (float)(s1 - s0) * frac;
    }
}

static float fx_gm_read_tap(const fx_grain_mem_t *__restrict gm, float back)
{
    int32_t cap = (int32_t)gm->buf_cap;
    return fx_gm_read_raw(gm, cap, (float)cap, (float)gm->write_pos, back, gm->active_qual == BEADY_QUAL_SCORCH);
}

static int fx_gm_write(fx_grain_mem_t *gm, float in, uint8_t qual)
{
    float x;
    if (qual == BEADY_QUAL_SUNNY) {
        gm->sunny_phase = (uint8_t)((gm->sunny_phase + 1u) & 3u);
        if (gm->sunny_phase == 3u) return 0;
        x = fx_soft_clip(in);
        gm->buf[gm->write_pos] = (int16_t)(((int32_t)(x * 32767.0f)) & ~15);
    } else if (qual == BEADY_QUAL_TAPE || qual == BEADY_QUAL_SCORCH) {
        gm->aa_in += 0.62f * (in - gm->aa_in);
        gm->half_phase ^= 1u;
        if (gm->half_phase) return 0;
        x = fx_soft_clip(gm->aa_in);
        if (qual == BEADY_QUAL_SCORCH) {
            int8_t *b8 = (int8_t *)(void *)gm->buf;
            b8[gm->write_pos] = fx_ulaw_enc(x);
        } else {
            gm->buf[gm->write_pos] = (int16_t)(x * 32767.0f);
        }
    } else {
        x = fx_soft_clip(in);
        gm->buf[gm->write_pos] = (int16_t)(x * 32767.0f);
    }
    if (++gm->write_pos >= gm->buf_cap) gm->write_pos = 0u;
    return 1;
}

static void fx_grain_env_start(fx_grain_t *g, float dur_samp, float shape)
{
    float s = fx_clamp(shape, 0.0f, 1.0f);
    float sus = 1.0f - 3.0f * s;
    float sh = (s - 0.33333333f) * 1.5f;
    float atk, rel, d_atk, d_sus, d_rel;
    if (sus < 0.0f) sus = 0.0f;
    if (sh < 0.0f) sh = 0.0f;
    else if (sh < 0.5f) sh = sh * sh * sh * 4.0f;
    atk = sh;
    rel = (1.0f - atk) * (1.0f - sus);
    d_atk = dur_samp * atk;
    if (d_atk < 22.0f * (1.0f + 3.0f * sus)) d_atk = 22.0f * (1.0f + 3.0f * sus);
    d_sus = dur_samp * sus;
    if (d_sus < 2.0f) d_sus = 2.0f;
    d_rel = dur_samp * rel;
    if (d_rel < 220.0f) d_rel = 220.0f;
    g->stage = 0u;
    g->env_ph = 0.0f;
    g->env_inc[0] = 1.0f / d_atk;
    g->env_inc[1] = 1.0f / d_sus;
    g->env_inc[2] = 1.0f / d_rel;
    g->smooth = atk < 0.5f ? 2.0f * atk : 2.0f - 2.0f * atk;
}

static inline float fx_grain_env_step(fx_grain_t *g)
{
    float v;
    if (g->stage >= 3u) return 0.0f;
    if (g->stage == 1u) {
        v = 1.0f;
    } else {
        float t = (g->stage == 0u) ? g->env_ph : (1.0f - g->env_ph);
        float base = (g->stage == 0u) ? t : (t * t) * (t * t);
        float ss = t * t * (3.0f - 2.0f * t);
        v = base + (ss - base) * g->smooth;
    }
    g->env_ph += g->env_inc[g->stage];
    if (g->env_ph >= 1.0f) {
        g->env_ph -= 1.0f;
        g->stage++;
        if (g->stage >= 3u) return 0.0f;
    }
    return v;
}

static float fx_bd_rnd_grain(float base, float rnd, float range, int clamp01)
{
    float r, u, blend;
    if (rnd > -0.005f && rnd < 0.005f) return base;
    if (rnd > 0.0f) {
        blend = rnd;
    } else {
        blend = -rnd * fx_randf_u32(&fxa_rng) * 3.0f;
        if (blend > 1.0f) blend = 1.0f;
        blend = blend * blend * blend;
    }
    u = clamp01 ? (fx_randf_u32(&fxa_rng) * range - base) : ((fx_randf_u32(&fxa_rng) * 2.0f - 1.0f) * range);
    r = base + u * blend;
    if (clamp01) r = fx_clamp(r, 0.0f, 1.0f);
    return r;
}

static float fx_bd_rw_step(fx_grain_mem_t *gm, int idx, float rnd)
{
    float step = (rnd <= 0.0f ? 0.000018f : 0.00014f) * 16.0f;
    float ph = gm->rw_phase[idx] + step;
    if (ph >= 1.0f) {
        ph -= 1.0f;
        gm->rw_from[idx] = gm->rw_to[idx];
        gm->rw_to[idx] = fx_randf_u32(&fxa_rng) * 2.0f - 1.0f;
    }
    gm->rw_phase[idx] = ph;
    {
        float ss = ph * ph * (3.0f - 2.0f * ph);
        return (gm->rw_from[idx] + (gm->rw_to[idx] - gm->rw_from[idx]) * ss) * rnd;
    }
}

static const uint16_t DIFF_LEN[4] = { 113, 162, 241, 399 };
static float fx_diffuse(fx_grain_mem_t *__restrict gm, float x)
{
    int16_t *__restrict buf = gm->diff_buf;
    float y = x * 32767.0f;
    int k;
    for (k = 0; k < 4; k++) {
        uint32_t pos = gm->diff_pos[k];
        float d = (float)buf[pos];
        float w = fx_clamp(y + 0.625f * d, -32767.0f, 32767.0f);
        buf[pos] = (int16_t)w;
        y = d - 0.625f * w;
        if (++pos >= DIFF_LEN[k]) pos = 0;
        gm->diff_pos[k] = (uint16_t)pos;
        buf += DIFF_LEN[k];
    }
    return y * (1.0f / 32767.0f);
}

static void fx_gm_reset(uint8_t qual, float init_back_s)
{
    fx_grain_mem_t *gm = &fxa_mem.grain;
    memset(gm, 0, sizeof(*gm));
    gm->buf_cap = (qual == BEADY_QUAL_SCORCH) ? (uint32_t)(FX_GRAIN_RING_LEN * 2u) : (uint32_t)FX_GRAIN_RING_LEN;
    gm->gain = 1.0f;
    gm->lim_env = 1.0f;
    gm->active_qual = qual;
    gm->last_note_seq = fxa_note_seed_seq;
    {
        float b = init_back_s * 44100.0f * fx_gm_rate_scale(qual);
        float maxb = (float)(gm->buf_cap - 4u);
        if (b < 4.0f) b = 4.0f;
        if (b > maxb) b = maxb;
        gm->bd_back[0] = b;
        gm->bd_back[1] = b;
    }
}

static void fx_grain_spawn_one(int is_beads, uint8_t qual, const float k[4],
                               float pitch_st, float pitch_ratio, float base_back_s,
                               float rscale, float maxb, int random_rate,
                               const float rnd[4], float stereo_w)
{
    fx_grain_mem_t *gm = &fxa_mem.grain;
    int i, pick = -1;
    float oldest_age = -1.0f;
    for (i = 0; i < FX_N_GRAINS; i++) {
        fx_grain_t *g = &gm->grains[i];
        if (g->stage >= 3u || g->len <= 0.0f) { pick = i; break; }
        if (g->age > oldest_age) { oldest_age = g->age; pick = i; }
    }
    if (pick < 0) return;
    {
        fx_grain_t *g = &gm->grains[pick];
        float pos01, size_s, shape01, gpitch, back_b, pan, spread;
        int rev = 0;
        if (is_beads) {
            float max_s = fx_beads_max_s(qual);
            float sz_k = fx_bd_rnd_grain(fx_clamp(k[1], 0.0f, FX_BEADS_DELAY_K - 0.005f), rnd[1], 0.65f, 1);
            float p_st = fx_bd_rnd_grain(pitch_st, rnd[2], 24.0f, 0);
            float t_n = fx_clamp(base_back_s / max_s, 0.0f, 1.0f);
            t_n = fx_bd_rnd_grain(t_n, rnd[0], 0.85f, 1);
            back_b = 4.0f + t_n * (maxb - 8.0f);
            size_s = fx_beads_size_s(sz_k, &rev);
            shape01 = fx_bd_rnd_grain(k[3], rnd[3], 1.0f, 1);
            gpitch = (p_st > -0.02f && p_st < 0.02f) ? 1.0f : fm_exp2f(p_st * (1.0f / 12.0f));
            spread = fm_fabsf(rnd[0]) + fm_fabsf(rnd[1]) + fm_fabsf(rnd[2]) + fm_fabsf(rnd[3])
                   + (random_rate ? 0.35f : 0.12f);
            if (spread > 1.0f) spread = 1.0f;
        } else {
            float jr = rnd[0];
            pos01 = fx_clamp(k[0] + (fx_randf_u32(&fxa_rng) * 2.0f - 1.0f) * jr * 0.28f, 0.0f, 1.0f);
            back_b = 24.0f + pos01 * (maxb - 48.0f);
            size_s = fx_cloud_size_s(k[1]) * (0.85f + fx_randf_u32(&fxa_rng) * 0.30f);
            shape01 = k[3] < 0.75f ? (k[3] * (0.66f / 0.75f)) : 0.66f;
            gpitch = pitch_ratio * (1.0f + (fx_randf_u32(&fxa_rng) * 2.0f - 1.0f) * jr * 0.04f);
            spread = stereo_w;
        }
        gpitch = fx_clamp(gpitch, 0.125f, 4.0f);
        g->pos = back_b;
        g->pitch = (rev ? -gpitch : gpitch) * rscale;
        g->rev = (uint8_t)rev;
        g->len = size_s * 44100.0f;
        if (g->len < 440.0f) g->len = 440.0f;
        g->age = 0.0f;
        fx_grain_env_start(g, g->len, shape01);
        pan = fx_clamp(0.5f + (fx_randf_u32(&fxa_rng) - 0.5f) * spread, 0.0f, 1.0f);
        g->pan_l = (1.0f - pan) * (1.29f - 0.29f * (1.0f - pan));
        g->pan_r = pan * (1.29f - 0.29f * pan);
        bd_last_grain = pick;
    }
}

static __attribute__((noinline)) void fx_grain_process_block(
    int is_beads, uint8_t qual, const float k[4], float pitch_st, float pitch_ratio,
    float base_back_s, float rate_hz, uint8_t freeze, const float rnd[4], float fb_amt,
    float stereo_w, float smear, int note_trig,
    const float *__restrict in_l, const float *__restrict in_r,
    float *__restrict out_l, float *__restrict out_r, uint32_t n)
{
    static const float DIV_RATIOS[6] = { 0.25f, 0.333333f, 0.5f, 0.666667f, 0.75f, 1.0f };
    fx_grain_mem_t *__restrict gm = &fxa_mem.grain;
    int is_ulaw = (qual == BEADY_QUAL_SCORCH);
    int32_t cap = (int32_t)gm->buf_cap;
    float fcap = (float)cap;
    float maxb = fcap - 6.0f;
    float rscale = fx_gm_rate_scale(qual);
    float lp_c = (qual == BEADY_QUAL_SCORCH) ? 0.42f
               : (qual == BEADY_QUAL_TAPE)   ? 0.68f
               : (qual == BEADY_QUAL_SUNNY)  ? 0.86f : 0.98f;
    float drive = (qual == BEADY_QUAL_SCORCH) ? 1.75f
                : (qual == BEADY_QUAL_TAPE)   ? 1.40f
                : (qual == BEADY_QUAL_SUNNY)  ? 1.20f : 1.00f;
    float fb_scale = fb_amt * 1.15f;
    float fb_sat_w = 0.45f + 0.55f * fb_amt;
    int random_rate = k[2] > 0.5f;
    int is_note = fx_density_is_note(k[2]);
    float spawn_period = rate_hz > 0.01f ? (44100.0f / rate_hz) : 0.0f;
    float tgt_d = (is_beads && k[1] >= FX_BEADS_DELAY_K) ? 1.0f : 0.0f;
    float dmix = 0.0f;
    float rc = (qual == BEADY_QUAL_SCORCH) ? 0.55f : 0.75f;
    float bw = fx_clamp(0.5f * (1.0f + rnd[1]), 0.0f, 1.0f);
    float tc = 0.05f + 0.95f * bw * bw;
    float div_r = 1.0f, r_scale = 1.0f;
    float win_b = 2646.0f * rscale;
    float inv_win_b = 1.0f / win_b;
    float tap_pw = fx_clamp(k[3], 0.12f, 0.95f);
    float tap_inv_pw = 1.0f / tap_pw;
    float tap_inv_1mpw = 1.0f / (1.0f - tap_pw);
    float tap_depth = fx_clamp((k[3] - 0.12f) * 1.15f, 0.0f, 1.0f);
    float wow_off = 0.0f;
    float target_b = base_back_s * 44100.0f * rscale;
    float p_eff = pitch_ratio, head_inc = (1.0f - pitch_ratio) * rscale * inv_win_b;
    float tap_inc = 1.0f / 882.0f;
    float gain_tgt = 1.0f;
    uint32_t si;

    if (!is_beads) {
        dmix = (k[3] > 0.75f ? (k[3] - 0.75f) * 4.0f : 0.0f) + smear * 0.85f;
        if (dmix > 1.0f) dmix = 1.0f;
        gm->delay_xfade = 0.0f;
    } else {
        if (k[2] < 0.47f) {
            int di = (int)(k[2] * (6.0f / 0.47f));
            if (di < 0) di = 0; else if (di > 5) di = 5;
            div_r = DIV_RATIOS[di];
        } else if (k[2] > 0.53f) {
            r_scale = 1.0f - (k[2] - 0.53f) * 0.78f;
        }
    }

    for (si = 0u; si < n; si++) {
        float in_m = 0.5f * (in_l[si] + in_r[si]);
        float gl = 0.0f, gr = 0.0f, wsum = 0.0f;
        int wrote;
        float fwp;

        if ((si & 15u) == 0u) {
            if (qual == BEADY_QUAL_SCORCH) {
                gm->bd_wow_ph += 0.95f * (16.0f / 44100.0f); if (gm->bd_wow_ph >= 1.0f) gm->bd_wow_ph -= 1.0f;
                gm->bd_flut_ph += 6.7f * (16.0f / 44100.0f); if (gm->bd_flut_ph >= 1.0f) gm->bd_flut_ph -= 1.0f;
                wow_off = (fx_fast_sin01(gm->bd_wow_ph) * 28.0f + fx_fast_sin01(gm->bd_flut_ph) * 6.0f) * rscale;
            }
            if (is_beads && gm->delay_xfade > 0.001f) {
                float rw_t = rnd[0] != 0.0f ? fx_bd_rw_step(gm, 0, rnd[0]) : 0.0f;
                float rw_p = rnd[2] != 0.0f ? fx_bd_rw_step(gm, 2, rnd[2]) : 0.0f;
                float period_s = gm->bd_back[0] / rscale;
                target_b = fx_clamp(base_back_s * 44100.0f * rscale * (1.0f + rw_t * 0.15f) * div_r, 8.0f, maxb);
                p_eff = rw_p != 0.0f ? fm_exp2f(fx_clamp(pitch_st + rw_p * 12.0f, -24.0f, 24.0f) * (1.0f / 12.0f)) : pitch_ratio;
                head_inc = (1.0f - p_eff) * rscale * inv_win_b;
                if (period_s < 882.0f) period_s = 882.0f;
                tap_inc = 1.0f / period_s;
            }
        }

        {
            float fb_mono = 0.5f * (gm->fb_l + gm->fb_r);
            float dc = fb_mono - gm->dc_x[0] + 0.996f * gm->dc_y[0];
            float fb_in;
            gm->dc_x[0] = fb_mono; gm->dc_y[0] = dc;
            gm->lp_fb[0] += lp_c * (dc - gm->lp_fb[0]);
            fb_in = in_m + gm->lp_fb[0] * fb_scale;
            if (drive > 1.01f) fb_in = in_m + (fx_soft_clip(fb_in * drive) - in_m) * fb_sat_w;
            if ((si & 7u) == 0u) {
                float a = fm_fabsf(fb_in);
                float tgt = a > 0.92f ? (0.92f / a) : 1.0f;
                gm->lim_env += (tgt - gm->lim_env) * (tgt < gm->lim_env ? 0.48f : 0.004f);
            }
            fb_in *= gm->lim_env;
            wrote = freeze ? 0 : fx_gm_write(gm, fb_in, qual);
        }
        fwp = (float)gm->write_pos;

        if (is_beads && gm->delay_xfade != tgt_d) {
            gm->delay_xfade += (tgt_d - gm->delay_xfade) * (1.0f / 600.0f);
            if (gm->delay_xfade < 0.001f && tgt_d == 0.0f) gm->delay_xfade = 0.0f;
            if (gm->delay_xfade > 0.999f && tgt_d == 1.0f) gm->delay_xfade = 1.0f;
        }

        if (gm->delay_xfade < 0.999f) {
            int want_spawn = 0;
            if (is_note) {
                if (note_trig && si == 0u) want_spawn = 1;
            } else if (spawn_period > 0.0f) {
                gm->next_spawn -= 1.0f;
                if (gm->next_spawn <= 0.0f) {
                    want_spawn = 1;
                    gm->next_spawn = random_rate ? (spawn_period * 2.0f * fx_randf_u32(&fxa_rng)) : spawn_period;
                }
            }
            if (want_spawn) {
                fx_grain_spawn_one(is_beads, qual, k, pitch_st, pitch_ratio, base_back_s,
                                   rscale, maxb, random_rate, rnd, stereo_w);
            }
            {
                int gi;
                float w_adv = wrote ? 1.0f : 0.0f;
                for (gi = 0; gi < FX_N_GRAINS; gi++) {
                    fx_grain_t *g = &gm->grains[gi];
                    float env, smp, rp;
                    if (g->stage >= 3u || g->len <= 0.0f) continue;
                    env = fx_grain_env_step(g);
                    if (g->stage >= 3u) { g->len = 0.0f; continue; }
                    rp = fx_clamp(g->pos + wow_off, 2.0f, maxb);
                    smp = fx_gm_read_raw(gm, cap, fcap, fwp, rp, is_ulaw) * env;
                    gl += smp * g->pan_l;
                    gr += smp * g->pan_r;
                    wsum += env;
                    g->pos += w_adv - g->pitch;
                    if (g->pos < 2.0f) g->pos += maxb - 4.0f;
                    else if (g->pos > maxb) g->pos -= maxb - 4.0f;
                    g->age += 1.0f;
                }
            }
            if ((si & 7u) == 0u) gain_tgt = wsum > 1.0f ? fm_rsqrtf(wsum) : 1.0f;
            gm->gain += (gain_tgt - gm->gain) * 0.0015f;
            {
                float gs = gm->gain * (0.85f / 32767.0f);
                gl *= gs;
                gr *= gs;
            }
        }

        if (is_beads && gm->delay_xfade > 0.001f) {
            float dl_s, dr_s;
            gm->bd_back[0] += (target_b - gm->bd_back[0]) * 0.00035f;
            if (fm_fabsf(p_eff - 1.0f) < 0.003f) {
                dl_s = fx_gm_read_tap(gm, fx_clamp(gm->bd_back[0] + wow_off, 2.0f, maxb)) * (1.0f / 32767.0f);
                dr_s = fx_gm_read_tap(gm, fx_clamp(gm->bd_back[0] * r_scale + wow_off, 2.0f, maxb)) * (1.0f / 32767.0f);
            } else {
                float ph0 = gm->bd_head_ph;
                float ph1 = ph0 + 0.5f;
                float w0, w1, ds[2];
                int ch;
                if (ph1 >= 1.0f) ph1 -= 1.0f;
                gm->bd_head_ph += head_inc;
                if (gm->bd_head_ph >= 1.0f) gm->bd_head_ph -= 1.0f;
                else if (gm->bd_head_ph < 0.0f) gm->bd_head_ph += 1.0f;
                w0 = ph0 < 0.5f ? (2.0f * ph0) : (2.0f * (1.0f - ph0));
                w1 = 1.0f - w0;
                for (ch = 0; ch < 2; ch++) {
                    float bb = (ch ? (gm->bd_back[0] * r_scale) : gm->bd_back[0]) + wow_off;
                    float b0 = fx_clamp(bb + ph0 * win_b, 2.0f, maxb);
                    float b1 = fx_clamp(bb + ph1 * win_b, 2.0f, maxb);
                    ds[ch] = (fx_gm_read_tap(gm, b0) * w0 + fx_gm_read_tap(gm, b1) * w1) * (1.0f / 32767.0f);
                }
                dl_s = ds[0]; dr_s = ds[1];
            }
            if (k[3] > 0.12f) {
                float ph, tap_env;
                gm->bd_tap_ph += tap_inc;
                if (gm->bd_tap_ph >= 1.0f) gm->bd_tap_ph -= 1.0f;
                ph = gm->bd_tap_ph;
                tap_env = (ph < tap_pw) ? (ph * tap_inv_pw) : (1.0f - (ph - tap_pw) * tap_inv_1mpw);
                tap_env = 1.0f + (tap_env - 1.0f) * tap_depth;
                dl_s *= tap_env;
                dr_s *= tap_env;
            }
            gm->tone_lp[0] += tc * (dl_s - gm->tone_lp[0]);
            gm->tone_lp[1] += tc * (dr_s - gm->tone_lp[1]);
            dl_s = gm->tone_lp[0];
            dr_s = gm->tone_lp[1];
            gl += (dl_s - gl) * gm->delay_xfade;
            gr += (dr_s - gr) * gm->delay_xfade;
        }

        if (dmix > 0.005f) {
            float dm = fx_diffuse(gm, 0.5f * (gl + gr));
            gl += (dm - gl) * dmix;
            gr += (dm * 0.5f - gr) * dmix;
        }

        if (qual == BEADY_QUAL_TAPE || qual == BEADY_QUAL_SCORCH) {
            gm->aa_out[0] += rc * (gl - gm->aa_out[0]);
            gm->aa_out[1] += rc * (gr - gm->aa_out[1]);
            gl = gm->aa_out[0];
            gr = gm->aa_out[1];
        }

        gm->fb_l = gl;
        gm->fb_r = gr;
        out_l[si] = gl;
        out_r[si] = gr;
    }

    /* Snapshot grain state for verbatim Crescent Beady visualizer */
    {
        int gi;
        for (gi = 0; gi < FX_N_GRAINS; gi++) {
            const fx_grain_t *g = &gm->grains[gi];
            bd_gr_viz[gi].pos = g->pos;
            bd_gr_viz[gi].inc = g->pitch;
            bd_gr_viz[gi].age = g->age;
            bd_gr_viz[gi].len = (g->stage < 3u) ? g->len : 0.0f;
            bd_gr_viz[gi].inv_len = g->len > 1.0f ? (1.0f / g->len) : 0.0f;
            bd_gr_viz[gi].pan = g->pan_r;
        }
    }
}

static void fxa_switch_algo(uint8_t algo, uint8_t sub, float k0, uint16_t tempo_bpm)
{
    fxa_last_algo = algo;
    fxa_last_sub = sub;
    fxa_awake_samples = 0u;
    fxa_grain_write = 0u;
    fxa_pp_write = 0u;
    fxa_pp_lp[0] = fxa_pp_lp[1] = 0.0f;
    fxa_td_lp = fxa_td_hp = fxa_td_hiss_lp = 0.0f;
    fxa_td_lp_r = fxa_td_hp_r = 0.0f;
    fxa_td_drop_env = 1.0f;
    fxa_td_wp_frac = 0.0f;
    fxa_td_speed = 1.0f;
    fxa_td_prev_rec = 0.0f;
    fxa_td_frz_pos = 0.0f;
    fxa_td_was_frozen = 0u;
    memset(bd_gr_viz, 0, sizeof(bd_gr_viz));
    if (algo == FXA_BEADY) {
        uint8_t q = sub < N_BEADY_QUAL ? sub : BEADY_QUAL_COLD;
        fx_gm_reset(q, fx_beads_time_s(k0, (float)tempo_bpm, q));
    } else if (algo == FXA_CLOUDY) {
        uint8_t cs = sub % N_CLD_SUB;
        if (cs == CLD_SUB_GRAN) {
            fx_gm_reset(BEADY_QUAL_COLD, fx_beads_time_s(k0, (float)tempo_bpm, BEADY_QUAL_COLD));
        } else {
            int cm = (cs == CLD_SUB_LOOP) ? CLOUDY_MODE_LOOP : CLOUDY_MODE_STRETCH;
            memset(fxa_mem.raw, 0, sizeof(fxa_mem.raw));
            cloudy_fx_init(fxa_mem.raw, sizeof(fxa_mem.raw), cm);
        }
    } else if (algo == FXA_SAP) {
        memset(&fxa_mem.sap, 0, sizeof(fxa_mem.sap));
        sap_init(&fxa_mem.sap, 0x53415021u);
    } else if (algo == FXA_TRYAD) {
        memset(&fxa_mem.tryad, 0, sizeof(fxa_mem.tryad));
        tryad_init(&fxa_mem.tryad, 0x54525941u);
    } else {
        memset(fxa_mem.grain_buf, 0, sizeof(fxa_mem.grain_buf));
        fxa_pp_back = fx_pp_time_s(k0, (float)tempo_bpm) * 44100.0f;
        fxa_td_back = fx_td_time_s(k0, (float)tempo_bpm) * 44100.0f;
    }
}

/* ---------------- Exact Crescent Tape Delay & Ping Pong in .app_ram (0 Flash calls!) ---------------- */
static inline __attribute__((always_inline)) float fx_td_read_abs(const int16_t *buf, float pos)
{
    int32_t i0, i1;
    float frac, a;
    if (pos < 0.0f) pos += (float)FX_GRAIN_BUF_LEN;
    if (pos >= (float)FX_GRAIN_BUF_LEN) pos -= (float)FX_GRAIN_BUF_LEN;
    i0 = (int32_t)pos;
    if (i0 < 0) i0 += (int32_t)FX_GRAIN_BUF_LEN;
    if (i0 >= (int32_t)FX_GRAIN_BUF_LEN) i0 -= (int32_t)FX_GRAIN_BUF_LEN;
    frac = pos - (float)i0;
    if (frac < 0.0f || frac >= 1.0f) frac = 0.0f;
    i1 = (i0 + 1 == (int32_t)FX_GRAIN_BUF_LEN) ? 0 : (i0 + 1);
    a = (float)buf[i0];
    return (a + ((float)buf[i1] - a) * frac) * (1.0f / 32767.0f);
}

static inline __attribute__((always_inline)) float fx_pp_read(const int16_t *buf, uint32_t write, float back)
{
    float pos = (float)write - back, frac, a;
    int32_t i0, i1;
    if (pos < 0.0f) pos += (float)FX_PP_LEN;
    i0 = (int32_t)pos;
    if (i0 < 0) i0 += (int32_t)FX_PP_LEN;
    if (i0 >= (int32_t)FX_PP_LEN) i0 -= (int32_t)FX_PP_LEN;
    frac = pos - (float)i0;
    if (frac < 0.0f || frac >= 1.0f) frac = 0.0f;
    i1 = (i0 + 1 == (int32_t)FX_PP_LEN) ? 0 : (i0 + 1);
    a = (float)buf[i0];
    return (a + ((float)buf[i1] - a) * frac) * (1.0f / 32767.0f);
}

typedef struct {
    float target, fb_gain, in_drive, fb_drive, inv_fb_norm, wear, c_lp, c_hp, out_g;
    float q_steps, q_inv, q_mix, speed, width, env_act;
    uint8_t freeze;
} fx_td_p_t;

static PLAT_RAM_CODE __attribute__((noinline)) void fx_tape_dly_ram(
    const float *__restrict send_a_l, const float *__restrict send_a_r,
    float *__restrict wa_l, float *__restrict wa_r, uint32_t n,
    const fx_td_p_t *__restrict p)
{
    int16_t *__restrict buf = fxa_mem.grain_buf;
    uint32_t i, wr = fxa_grain_write, frz_base = fxa_td_frz_base, rng = fxa_rng;
    float back = fxa_td_back, wph = fxa_td_wow_ph, fph = fxa_td_flut_ph;
    float tdlp = fxa_td_lp, tdhp = fxa_td_hp, lpl2 = fxa_pp_lp[0];
    float lpr1 = fxa_td_lp_r, lpr2 = fxa_pp_lp[1], hpr = fxa_td_hp_r;
    float hisslp = fxa_td_hiss_lp, drop = fxa_td_drop_env;
    float wp_frac = fxa_td_wp_frac, spd = fxa_td_speed, prev_rec = fxa_td_prev_rec, fpos = fxa_td_frz_pos;
    uint8_t was_frz = fxa_td_was_frozen;
    float wear = p->wear, c_lp = p->c_lp, c_hp = p->c_hp, act = p->env_act;

    if (spd < 0.1f) spd = 1.0f;
    if (p->freeze && !was_frz) {
        frz_base = wr;
        fpos = 0.0f;
        was_frz = 1u;
    } else if (!p->freeze) {
        was_frz = 0u;
    }

    for (i = 0; i < n; i++) {
        float in_m = 0.5f * (send_a_l[i] + send_a_r[i]);
        float mod = 0.0f, hiss = 0.0f, crackle = 0.0f;
        float tl, tr, tl_d, tr_d, wl_f, wr_f, wl_raw, wr_raw, mid, side;

        back += (p->target - back) * 0.00035f;
        spd  += (p->speed - spd) * 0.004f;
        wph  += 1.2471655e-5f * spd; if (wph >= 1.0f) wph -= 1.0f;
        fph  += 1.5419501e-4f * spd; if (fph >= 1.0f) fph -= 1.0f;

        if (wear > 0.005f && !p->freeze) {
            float wow_d = wear * fx_clamp(back * 0.032f, 18.0f, 750.0f);
            float flut_d = wear * wear * 65.0f;
            float rn = fx_randf_u32(&rng) * 2.0f - 1.0f;
            mod = fx_fast_sin01(wph) * wow_d + fx_fast_sin01(fph) * flut_d;
            hisslp += 0.38f * (rn - hisslp);
            hiss = (rn - hisslp) * (wear * wear * 0.055f) * act;
            if (wear > 0.30f && (rng & 0xFFFFu) < (uint32_t)(wear * wear * 28.0f))
                crackle = (fx_randf_u32(&rng) * 2.0f - 1.0f) * (0.20f * wear) * act;
            if (wear > 0.25f && (rng & 0xFFFFFu) < (uint32_t)(wear * wear * 55.0f))
                drop *= (1.0f - 0.72f * wear);
            drop += (1.0f - drop) * 0.00055f;
        } else {
            drop = 1.0f;
        }

        if (p->freeze) {
            float flen = fx_clamp(back, 32.0f, (float)(FX_GRAIN_BUF_LEN - 16u));
            float start, pos_r;
            while (fpos >= flen) fpos -= flen;
            start = (float)frz_base - flen;
            if (start < 0.0f) start += (float)FX_GRAIN_BUF_LEN;
            pos_r = fpos - flen * 0.032f;
            if (pos_r < 0.0f) pos_r += flen;
            tl = fx_td_read_abs(buf, start + fpos);
            tr = fx_td_read_abs(buf, start + pos_r);
            fpos += spd;
            if (fpos >= flen) fpos -= flen;
        } else {
            float wp_f = (float)wr + wp_frac;
            float back_l = fx_clamp(back + mod, 32.0f, (float)(FX_GRAIN_BUF_LEN - 16u));
            float back_r = fx_clamp(back * 0.962f - mod * 0.65f, 32.0f, (float)(FX_GRAIN_BUF_LEN - 16u));
            tl = fx_td_read_abs(buf, wp_f - back_l);
            tr = fx_td_read_abs(buf, wp_f - back_r);
        }

        tl_d = tl * drop;
        tr_d = tr * drop;

        /* 2-pole LP + 1-pole HP tone stack on wet stereo outputs */
        tdlp += c_lp * (tl_d - tdlp);
        lpl2 += c_lp * (tdlp - lpl2);
        tdhp += c_hp * (lpl2 - tdhp);
        wl_f = lpl2 - tdhp;

        lpr1 += c_lp * (tr_d - lpr1);
        lpr2 += c_lp * (lpr1 - lpr2);
        hpr  += c_hp * (lpr2 - hpr);
        wr_f = lpr2 - hpr;

        if (!p->freeze) {
            float next_f = wp_frac + spd;
            int32_t adv = (int32_t)next_f;
            wp_frac = next_f - (float)adv;
            float fb_in = tdlp - tdhp * 0.55f;
            float d = fb_in * p->fb_drive;
            float bias = (0.24f + 0.38f * wear) * d * fm_fabsf(d) * 0.35f;
            float sat = fx_tape_sat(d + bias);
            if (p->q_mix > 0.0f) {
                float q = fm_floorf(sat * p->q_steps + 0.5f) * p->q_inv;
                sat += (q - sat) * p->q_mix;
            }
            float fb_sig = sat * p->inv_fb_norm;
            float rec = fx_tape_sat(in_m * p->in_drive + p->fb_gain * fb_sig + hiss + crackle);
            if (adv == 1) {
                buf[wr] = (int16_t)(rec * 32767.0f);
                if (++wr >= FX_GRAIN_BUF_LEN) wr = 0u;
                prev_rec = rec;
            } else if (adv > 1) {
                int32_t n_adv = adv <= 4 ? adv : 4;
                float inv = (n_adv == 2) ? 0.5f : ((n_adv == 3) ? 0.33333334f : 0.25f);
                float dr = rec - prev_rec;
                int32_t k;
                for (k = 1; k <= n_adv; k++) {
                    float v = prev_rec + dr * ((float)k * inv);
                    buf[wr] = (int16_t)(v * 32767.0f);
                    if (++wr >= FX_GRAIN_BUF_LEN) wr = 0u;
                }
                prev_rec = rec;
            }
        }

        wl_raw = wl_f * p->out_g + hiss * 0.72f + crackle * 0.55f;
        wr_raw = wr_f * p->out_g - hiss * 0.72f - crackle * 0.55f;
        mid = 0.5f * (wl_raw + wr_raw);
        side = 0.5f * (wl_raw - wr_raw) * p->width;
        wa_l[i] = mid + side;
        wa_r[i] = mid - side;
    }

    fxa_grain_write = wr; fxa_td_frz_base = frz_base; fxa_rng = rng;
    fxa_td_back = back; fxa_td_wow_ph = wph; fxa_td_flut_ph = fph;
    fxa_td_lp = fx_finite(tdlp); fxa_td_hp = fx_finite(tdhp); fxa_pp_lp[0] = fx_finite(lpl2);
    fxa_td_lp_r = fx_finite(lpr1); fxa_pp_lp[1] = fx_finite(lpr2); fxa_td_hp_r = fx_finite(hpr);
    fxa_td_hiss_lp = fx_finite(hisslp); fxa_td_drop_env = drop;
    fxa_td_wp_frac = wp_frac; fxa_td_speed = spd; fxa_td_prev_rec = prev_rec; fxa_td_frz_pos = fpos;
    fxa_td_was_frozen = was_frz;
}

static PLAT_RAM_CODE __attribute__((noinline)) void fx_ping_pong_ram(
    const float *__restrict send_a_l, const float *__restrict send_a_r,
    float *__restrict wa_l, float *__restrict wa_r, uint32_t n,
    float target, float fb, float lp_c, float width)
{
    int16_t *__restrict bl = fxa_mem.grain_buf;
    int16_t *__restrict br = fxa_mem.grain_buf + FX_PP_LEN;
    uint32_t i, wr = fxa_pp_write;
    float back = fxa_pp_back, lpl = fxa_pp_lp[0], lpr = fxa_pp_lp[1];
    float wl_in = 0.5f + 0.5f * width, wr_in = 0.5f - 0.5f * width;
    for (i = 0; i < n; i++) {
        float in_m = 0.5f * (send_a_l[i] + send_a_r[i]);
        back += (target - back) * 0.0004f;
        float dl = fx_pp_read(bl, wr, back);
        float dr = fx_pp_read(br, wr, back);
        lpl += lp_c * (dl - lpl);
        lpr += lp_c * (dr - lpr);
        wa_l[i] = lpl;
        wa_r[i] = lpr;
        bl[wr] = (int16_t)(fx_soft_clip(in_m * wl_in + fb * lpr) * 32767.0f);
        br[wr] = (int16_t)(fx_soft_clip(in_m * wr_in + fb * lpl) * 32767.0f);
        if (++wr >= FX_PP_LEN) wr = 0u;
    }
    fxa_pp_write = wr;
    fxa_pp_back = back;
    fxa_pp_lp[0] = fx_finite(lpl);
    fxa_pp_lp[1] = fx_finite(lpr);
}

/* ---------------- Master Bus: 2x-Oversampled C1 Analog Drives + Sidechain Comp (.app_ram) ---------------- */
static inline __attribute__((always_inline)) float fx_safety_lim(float x)
{
    /* 100% unity-transparent below +-0.92 (-0.72 dBFS), exact C1 slope match into +-1.0 (0 fdiv) */
    float ax = fm_fabsf(x);
    if (ax <= 0.92f) return x;
    float y = 0.92f + 0.08f * fx_tanh((ax - 0.92f) * 12.5f);
    return (x > 0.0f) ? y : -y;
}

static inline __attribute__((always_inline)) float master_drive_shaper(
    float s, uint8_t curve, float drv01, float gain, float bias)
{
    if (curve == MDRV_WARM) {
        return fx_soft_clip(s * (1.0f + drv01 * 2.4f) * 0.78f) * 1.28f;
    } else if (curve == MDRV_TAPE) {
        return fx_tanh(s * (gain * 0.85f));
    } else if (curve == MDRV_TUBE) {
        /* Smooth C1 asymmetric triode saturation (matches Crescent FDRV_TUBE: zero slope-kink at 0!) */
        return fx_soft_clip(s * (gain * 0.95f) + bias);
    } else {
        float pre = s * (gain * 2.2f);
        float c = fx_tanh(pre * 0.85f);
        float edge = fx_tanh((pre - c) * 0.65f);
        return fx_clamp(c + edge * (0.22f * drv01), -1.0f, 1.0f);
    }
}

static inline __attribute__((always_inline)) float master_drive_ch(
    float x, float *prev_x, uint8_t curve, float drv01, float gain, float inv_comp,
    float sag, float hf_c, float *lp, float *hf, float *dcx, float *dcy)
{
    float mid = 0.5f * ((*prev_x) + x);
    *prev_x = x;
    *lp += 0.016f * (x - *lp);
    if (curve == MDRV_WARM) {
        float add = (*lp) * (0.65f * drv01);
        float y0 = master_drive_shaper(mid + add, curve, drv01, gain, 0.0f);
        float y1 = master_drive_shaper(x   + add, curve, drv01, gain, 0.0f);
        return 0.5f * (y0 + y1) * inv_comp;
    } else if (curve == MDRV_TAPE) {
        float add = (*lp) * (0.40f * drv01);
        float y0 = master_drive_shaper(mid + add, curve, drv01, gain, 0.0f);
        float y1 = master_drive_shaper(x   + add, curve, drv01, gain, 0.0f);
        float sat = 0.5f * (y0 + y1);
        *hf += hf_c * (sat - *hf);
        return (*hf) * inv_comp * 1.06f;
    } else if (curve == MDRV_TUBE) {
        float bias = drv01 * (0.38f + 0.45f * sag);
        float y0 = master_drive_shaper(mid, curve, drv01, gain, bias);
        float y1 = master_drive_shaper(x,   curve, drv01, gain, bias);
        float y = 0.5f * (y0 + y1);
        float dc = y - (*dcx) + 0.994f * (*dcy);
        *dcx = y;
        *dcy = dc;
        return dc * inv_comp * 1.10f;
    } else {
        float sub = (*lp) * (0.48f * drv01);
        float y0 = master_drive_shaper(mid - sub, curve, drv01, gain, 0.0f);
        float y1 = master_drive_shaper(x   - sub, curve, drv01, gain, 0.0f);
        return 0.5f * (y0 + y1) * inv_comp * 1.10f;
    }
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
    float dpxl = mst_drv_prev_l, dpxr = mst_drv_prev_r;
    float dsag = mst_drv_sag;
    float hf_c = 0.78f - 0.56f * mst_drv;
    if (hf_c < 0.16f) hf_c = 0.16f;
    for (i = 0; i < n; i++) {
        float ml = fx_finite(dry_l[i]) + wa_l[i] * ret_a + wb_l[i] * ret_b;
        float mr = fx_finite(dry_r[i]) + wa_r[i] * ret_a + wb_r[i] * ret_b;

        if (do_drv) {
            float am = 0.5f * (fm_fabsf(ml) + fm_fabsf(mr));
            dsag += (am > dsag ? 0.018f : 0.0012f) * (am - dsag);
            ml = master_drive_ch(ml, &dpxl, dcurve, mst_drv, drv_gain, drv_inv_comp, dsag, hf_c, &dlpl, &dhfl, &ddcxl, &ddcyl);
            mr = master_drive_ch(mr, &dpxr, dcurve, mst_drv, drv_gain, drv_inv_comp, dsag, hf_c, &dlpr, &dhfr, &ddcxr, &ddcyr);
        } else {
            dpxl = ml;
            dpxr = mr;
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
            if (sc_in > env) env = sc_in + atk_coef * (env - sc_in);
            else env = sc_in + rel_coef * (env - sc_in);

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

        out_l[i] = fx_safety_lim(fx_finite(ml));
        out_r[i] = fx_safety_lim(fx_finite(mr));
    }
    mst_env = fx_finite(env);
    mst_sc_hp_x = fx_finite(hp_x); mst_sc_hp_y = fx_finite(hp_y);
    mst_drv_lp_l = fx_finite(dlpl); mst_drv_lp_r = fx_finite(dlpr);
    mst_drv_hf_l = fx_finite(dhfl); mst_drv_hf_r = fx_finite(dhfr);
    mst_drv_dcx_l = fx_finite(ddcxl); mst_drv_dcy_l = fx_finite(ddcyl);
    mst_drv_dcx_r = fx_finite(ddcxr); mst_drv_dcy_r = fx_finite(ddcyr);
    mst_drv_prev_l = fx_finite(dpxl); mst_drv_prev_r = fx_finite(dpxr);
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
    static const uint8_t SAP_ALPHA_TO_DSP[N_SAP_SUB] = {
        SAP_BURL, SAP_CONE, SAP_LATEX, SAP_SLICE, SAP_WOUND
    };
    uint32_t i;
    float *wa_l = fx_wa_l, *wa_r = fx_wa_r;
    float *wb_l = fx_wb_l, *wb_r = fx_wb_r;
    if (n > 256u) n = 256u;
    if (tempo_bpm < 20u) tempo_bpm = 120u;

    float k0 = (float)cfg->fx1_k[0] * 0.01f;
    float k1 = (float)cfg->fx1_k[1] * 0.01f;
    float k2 = (float)cfg->fx1_k[2] * 0.01f;
    float k3 = (float)cfg->fx1_k[3] * 0.01f;

    /* ---------------- 1. Send Bus A (FX1) ---------------- */
    int sub_switch = (cfg->fx1_algo == FXA_CLOUDY && (cfg->fx1_sub % N_CLD_SUB) != (fxa_last_sub % N_CLD_SUB))
                  || (cfg->fx1_algo == FXA_BEADY  && (cfg->fx1_sub % N_BEADY_QUAL) != (fxa_last_sub % N_BEADY_QUAL));
    if (cfg->fx1_algo != fxa_last_algo || sub_switch) {
        fxa_switch_algo(cfg->fx1_algo, cfg->fx1_sub, k0, tempo_bpm);
    }

    float ret_a = cfg->fx1_muted ? 0.0f : (float)cfg->fx1_ret * 0.01f;
    float env_a = 0.0f;
    float env_a_in = 0.0f;
    for (i = 0; i < n; i++) {
        float ain = fm_fabsf(send_a_l[i]) + fm_fabsf(send_a_r[i]);
        if (ain > env_a_in) env_a_in = ain;
    }
    int fx1_frozen = (cfg->fx1_algo == FXA_TAPE_DLY && cfg->fx1_p2[2] >= 50u)
                  || (cfg->fx1_algo == FXA_BEADY    && cfg->fx1_p2[3] >= 50u)
                  || (cfg->fx1_algo == FXA_CLOUDY   && cfg->fx1_p2[3] >= 50u);
    uint32_t fxa_hold_samps = FX_GRAIN_BUF_LEN + 8192u;
    if (cfg->fx1_algo == FXA_TAPE_DLY) {
        /* Account for slowed tape speed on Page 2 (down to 0.25x = 4x longer transit time) */
        if (cfg->fx1_p2[0] < 48u) {
            float spd = fm_exp2f(((float)cfg->fx1_p2[0] - 50.0f) * 0.48f * (1.0f / 12.0f));
            if (spd < 0.25f) spd = 0.25f;
            fxa_hold_samps = (uint32_t)((float)FX_GRAIN_BUF_LEN / spd) + 8192u;
        }
    } else if (cfg->fx1_algo == FXA_PING_PONG) {
        fxa_hold_samps = FX_PP_LEN * 2u + 8192u;
    } else if (cfg->fx1_algo == FXA_BEADY) {
        uint8_t qual = cfg->fx1_sub % N_BEADY_QUAL;
        fxa_hold_samps = (uint32_t)(fx_beads_max_s(qual) * 44100.0f) + 16384u;
    }
    if (env_a_in >= 1e-6f || fx1_frozen) {
        fxa_awake_samples = fxa_hold_samps;
    }
    int fxa_idle = (fxa_awake_samples == 0u && g_fviz.fx1_env < 1e-4f && !fx1_frozen &&
                    (cfg->fx1_algo == FXA_TAPE_DLY || cfg->fx1_algo == FXA_PING_PONG || cfg->fx1_algo == FXA_BEADY));

    if (fxa_idle) {
        memset(wa_l, 0, n * sizeof(float));
        memset(wa_r, 0, n * sizeof(float));
    } else if (cfg->fx1_algo == FXA_TAPE_DLY) {
        /* Exact Crescent Tape Delay (K1=TIME, K2=FEEDBACK, K3=WEAR, K4=DRIVE, KA=TONE; P2: SPEED/WIDTH/FREEZE) */
        fx_td_p_t td;
        float fbk = k1, wear = k2, drv = k3;
        float tone = (float)cfg->fx1_tone * 0.01f;
        float eff_tone = tone * (1.0f - 0.18f * wear);
        float hp_tilt = tone > 0.50f ? ((tone - 0.50f) * 2.0f) : 0.0f;
        float clp = 0.068f + 0.89f * eff_tone * eff_tone;
        float chp = 0.005f + 0.29f * hp_tilt * hp_tilt + 0.014f * wear;
        float dark_comp = clp < 0.25f ? ((0.25f - clp) * 3.8f) : 0.0f;
        float pitch_st = (cfg->fx1_p2[0] >= 48u && cfg->fx1_p2[0] <= 52u) ? 0.0f
                       : (((float)cfg->fx1_p2[0] - 50.0f) * 0.48f);
        td.target = fx_td_time_s(k0, (float)tempo_bpm) * 44100.0f;
        /* Exact unity small-signal feedback crunch (inv_fb_norm = 1/fb_drive) so DRIVE/WEAR
         * add warm harmonic saturation without pulling self-oscillation down to 50% FDBK.
         * Feedback decays cleanly up to ~91% knob (100% readout) and self-oscillates 100%..110%. */
        td.fb_gain = fbk * (1.00f + 0.16f * fbk * fbk);
        td.in_drive = fx_td_drive(drv) + 0.35f * wear;
        td.fb_drive = 1.0f + 0.6f * fbk * fbk + 2.4f * drv * drv + 1.2f * wear * wear;
        td.inv_fb_norm = 1.0f / td.fb_drive;
        td.wear = wear;
        if (wear > 0.25f) {
            float g = (wear - 0.25f) * (1.0f / 0.75f);
            td.q_steps = 18.0f - 13.0f * g;
            td.q_inv = 1.0f / td.q_steps;
            td.q_mix = 0.78f * g * g;
        } else {
            td.q_steps = 1.0f; td.q_inv = 1.0f; td.q_mix = 0.0f;
        }
        td.c_lp = clp;
        td.c_hp = chp;
        td.out_g = (1.15f + dark_comp + chp * 1.4f) / (1.0f + 0.35f * drv * drv);
        td.speed = (pitch_st == 0.0f) ? 1.0f : fm_exp2f(pitch_st * (1.0f / 12.0f));
        td.width = (float)cfg->fx1_p2[1] * 0.01f;
        td.freeze = (cfg->fx1_p2[2] >= 50u) ? 1u : 0u;
        td.env_act = fx_clamp((g_fviz.fx1_env_in + g_fviz.fx1_env) * 4.5f + 0.10f * wear, 0.0f, 1.0f);
        PLAT_FAR(fx_tape_dly_ram)(send_a_l, send_a_r, wa_l, wa_r, n, &td);
    } else if (cfg->fx1_algo == FXA_PING_PONG) {
        /* Exact Crescent Ping Pong (K1=TIME hybrid sync/free, K2=FEEDBACK, K3=WIDTH, K4=TONE) */
        float target = fx_pp_time_s(k0, (float)tempo_bpm) * 44100.0f;
        float fb = 0.95f * k1;
        float width = k2;
        float lp_c = 0.06f + 0.94f * k3 * k3;
        PLAT_FAR(fx_ping_pong_ram)(send_a_l, send_a_r, wa_l, wa_r, n, target, fb, lp_c, width);
    } else if (cfg->fx1_algo == FXA_BEADY) {
        /* Exact Crescent Beady (K1=TIME, K2=SIZE rev/fwd/DELAY, K3=DENSITY, K4=SHAPE; KA=QUAL; P2=PITCH/FDBK/RND/FREEZE) */
        uint8_t qual = cfg->fx1_sub % N_BEADY_QUAL;
        float kv[4] = { k0, k1, k2, k3 };
        float pitch_st = (cfg->fx1_p2[0] >= 48u && cfg->fx1_p2[0] <= 52u) ? 0.0f
                       : (((float)cfg->fx1_p2[0] - 50.0f) * 0.48f);
        float pitch_r = (pitch_st == 0.0f) ? 1.0f : fm_exp2f(pitch_st * (1.0f / 12.0f));
        float fb_amt = (float)cfg->fx1_p2[1] * 0.01f;
        float r_all = ((float)cfg->fx1_p2[2] - 50.0f) * 0.02f; /* -1..+1 attenurandomizer */
        float rnd[4] = { r_all, r_all * 0.65f, r_all * 0.35f, r_all * 0.5f };
        uint8_t frz = (cfg->fx1_p2[3] >= 50u) ? 1u : 0u;
        uint32_t seq_now = fxa_note_seed_seq;
        int note_trig = (fxa_mem.grain.last_note_seq != seq_now);
        fxa_mem.grain.last_note_seq = seq_now;
        fx_grain_process_block(1, qual, kv, pitch_st, pitch_r,
                               fx_beads_time_s(k0, (float)tempo_bpm, qual), fx_density_hz(k2),
                               frz, rnd, fb_amt, 0.75f, 0.0f, note_trig,
                               send_a_l, send_a_r, wa_l, wa_r, n);
    } else if (cfg->fx1_algo == FXA_CLOUDY) {
        uint8_t cs = cfg->fx1_sub % N_CLD_SUB;
        float pitch_st = (cfg->fx1_p2[0] >= 48u && cfg->fx1_p2[0] <= 52u) ? 0.0f
                       : (((float)cfg->fx1_p2[0] - 50.0f) * 0.48f);
        float smear = (float)cfg->fx1_p2[1] * 0.01f;
        float stereo = (float)cfg->fx1_p2[2] * 0.01f;
        uint8_t frz = (cfg->fx1_p2[3] >= 50u) ? 1u : 0u;
        if (cs == CLD_SUB_GRAN) {
            /* Exact Crescent Cloudy Granular (K1=POSITION, K2=SIZE, K3=DENSITY, K4=TEXTURE) */
            float kv[4] = { k0, k1, k2, k3 };
            float pitch_r = (pitch_st == 0.0f) ? 1.0f : fm_exp2f(pitch_st * (1.0f / 12.0f));
            float rnd[4] = { 0.15f, 0.0f, 0.0f, 0.0f };
            uint32_t seq_now = fxa_note_seed_seq;
            int note_trig = (fxa_mem.grain.last_note_seq != seq_now);
            fxa_mem.grain.last_note_seq = seq_now;
            fx_grain_process_block(0, BEADY_QUAL_COLD, kv, pitch_st, pitch_r,
                                   0.0f, fx_density_hz(k2), frz, rnd, 0.25f, stereo, smear,
                                   note_trig, send_a_l, send_a_r, wa_l, wa_r, n);
        } else {
            /* Exact Crescent Cloudy Loop & Stretch (K1=TIME/POS, K2=SIZE, K3=FEEDBACK, K4=TEXTURE!) */
            for (i = 0; i < n; i++) fx_in_m[i] = 0.5f * (send_a_l[i] + send_a_r[i]);
            cloudy_params_t cp;
            memset(&cp, 0, sizeof(cp));
            cp.mode = (cs == CLD_SUB_LOOP) ? CLOUDY_MODE_LOOP : CLOUDY_MODE_STRETCH;
            if (cs == CLD_SUB_LOOP && !frz) {
                float max_s = cloudy_fx_loop_max_s(fxa_mem.raw);
                cp.position = fx_clamp(fx_hybrid_time_s(k0, (float)tempo_bpm, 0.015f, max_s) / max_s, 0.0f, 1.0f);
            } else {
                cp.position = k0;
            }
            cp.size     = k1;
            cp.k3       = k2;      /* FEEDBACK (exact Crescent!) */
            cp.texture  = k3;      /* TEXTURE  (exact Crescent!) */
            cp.pitch_st = pitch_st;
            cp.smear    = smear;
            cp.stereo   = stereo;
            cp.freeze   = frz;
            cloudy_fx_process_block(fxa_mem.raw, &cp, fx_in_m, wa_l, wa_r, n);
        }
    } else if (cfg->fx1_algo == FXA_SAP) {
        uint8_t smode = SAP_ALPHA_TO_DSP[cfg->fx1_sub % N_SAP_SUB];
        sap_process_chunk(&fxa_mem.sap, smode, send_a_l, send_a_r, wa_l, wa_r, n, k0, k1, k2, k3);
    } else {
        /* Exact Crescent FX_TRYAD (K1=COUPLE, K2=DRIVE, K3=RATIO, K4=FILTER, KA=MORPH 0..100%, P2 K1=CYCLE freeze) */
        float cyc = (cfg->fx1_p2[0] >= 50u) ? 0.90f : 0.22f;
        float morph = fx_clamp((float)cfg->fx1_sub * 0.01f, 0.0f, 1.0f);
        tryad_set_note(&fxa_mem.tryad, fxa_track_note);
        tryad_set_params(&fxa_mem.tryad, k0, k1, k2, k3, cyc, morph);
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
    if (env_a >= 1e-5f || env_a_in >= 1e-6f || fx1_frozen) {
        fxa_awake_samples = fxa_hold_samps;
    } else if (fxa_awake_samples > n) {
        fxa_awake_samples -= n;
    } else {
        fxa_awake_samples = 0u;
    }
    g_fviz.fx1_env = env_a > g_fviz.fx1_env ? env_a : g_fviz.fx1_env * 0.90f;
    g_fviz.fx1_env_in = env_a_in > g_fviz.fx1_env_in ? env_a_in : g_fviz.fx1_env_in * 0.88f;
    g_fviz.fx1_phase += (float)n * (1.0f / 44100.0f);

    /* ---------------- 2. Send Bus B (FX2: Exact Crescent Clouds Reverb) ---------------- */
    /* K1=DECAY, K2=LO DAMP (10Hz..1.28kHz HP), K3=HI DAMP (LP), K4=DIFFUSE (0.15..0.85), KA=WIDTH (0..200%) */
    float r_dec  = (float)cfg->fx2_k[0] * 0.01f;
    float r_lo   = (float)cfg->fx2_k[1] * 0.01f;
    float r_hi   = (float)cfg->fx2_k[2] * 0.01f;
    float r_diff = (float)cfg->fx2_k[3] * 0.01f;
    float r_wid  = (float)cfg->fx2_width * 0.02f; /* 0..2.0 (exact Crescent 2.0 * width) */
    float ret_b  = cfg->fx2_muted ? 0.0f : (float)cfg->fx2_ret * 0.01f;

    float rev_time = fx_clamp(0.35f + 0.63f * r_dec, 0.0f, 0.98f);
    float rev_lp   = 0.97f - 0.37f * r_hi;
    float rev_diff = 0.15f + 0.70f * r_diff;
    if (cfg->fx2_algo == FXB_ROOM)      { rev_time *= 0.68f; }
    else if (cfg->fx2_algo == FXB_DARK) { rev_lp *= 0.62f; rev_time = fx_clamp(rev_time * 1.06f, 0.2f, 0.98f); }
    else if (cfg->fx2_algo == FXB_HALL) { rev_time = fx_clamp(rev_time * 1.05f, 0.2f, 0.98f); }

    float lo_fc = 10.0f * fm_exp2f(7.0f * r_lo);
    float lo_c = fx_clamp(FM_TWO_PI * lo_fc * (1.0f / 44100.0f), 0.0f, 1.0f);
    float w_same = 0.5f + 0.5f * r_wid;
    float w_cross = 0.5f - 0.5f * r_wid;

    float env_b_in = 0.0f;
    for (i = 0; i < n; i++) {
        wb_l[i] = fx_finite(send_b_l[i]);
        wb_r[i] = fx_finite(send_b_r[i]);
        float bin = fm_fabsf(wb_l[i]) + fm_fabsf(wb_r[i]);
        if (bin > env_b_in) env_b_in = bin;
    }
    if (env_b_in >= 1e-6f) fxb_awake_samples = 66150u; /* ~1.5 s minimum tank hold for short transients */
    float env_b = 0.0f;
    if (fxb_awake_samples > 0u || g_fviz.fx2_env >= 1e-4f) {
        clouds_reverb_set(&fxb_rev, 1.0f, rev_time, rev_diff, rev_lp, 0.55f);
        PLAT_FAR(clouds_reverb_process_block)(&fxb_rev, wb_l, wb_r, n);
        float lc0 = fxb_lc[0], lc1 = fxb_lc[1];
        for (i = 0; i < n; i++) {
            float wl = fx_finite(wb_l[i]);
            float wr = fx_finite(wb_r[i]);
            lc0 += lo_c * (wl - lc0); wl -= lc0;
            lc1 += lo_c * (wr - lc1); wr -= lc1;
            float sl = wl * w_same + wr * w_cross;
            float sr = wr * w_same + wl * w_cross;
            wb_l[i] = sl;
            wb_r[i] = sr;
            float a = fm_fabsf(sl) + fm_fabsf(sr);
            if (a > env_b) env_b = a;
        }
        fxb_lc[0] = fx_finite(lc0);
        fxb_lc[1] = fx_finite(lc1);
    } else {
        memset(wb_l, 0, n * sizeof(float));
        memset(wb_r, 0, n * sizeof(float));
    }
    if (env_b >= 1e-5f || env_b_in >= 1e-6f) {
        fxb_awake_samples = 66150u;
    } else if (fxb_awake_samples > n) {
        fxb_awake_samples -= n;
    } else {
        fxb_awake_samples = 0u;
    }
    g_fviz.fx2_env = env_b > g_fviz.fx2_env ? env_b : g_fviz.fx2_env * 0.90f;
    g_fviz.fx2_env_in = env_b_in > g_fviz.fx2_env_in ? env_b_in : g_fviz.fx2_env_in * 0.88f;

    /* ---------------- 3. Master Bus: Analog Drive + Sidechain Comp (.app_ram) ---------------- */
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
