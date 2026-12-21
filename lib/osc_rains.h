/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* RAINS: unified morphing 5-material stochastic-particle + phase-mod FM / sinusoidal wavefold DSP engine.
 *
 * Continuous KA BODY morph (0.00 .. 1.00 -> 0..4, coldest/brightest -> warmest/darkest):
 *   0.00 ICE     : High crystalline fractures with downward acoustic ice-skip chirp
 *   0.25 METAL   : Clangorous 2-op phase-mod FM + extra metallic sinusoidal wavefold shimmer
 *   0.50 CRYSTAL : Pure prismatic octaves/5ths + slowly blooming high shimmer harmonic on long tails
 *   0.75 GLASS   : Delicate singing wineglasses / glass curiosities (ethereal bowed swell at high ATTACK)
 *   1.00 WOOD    : -1 oct dark muted hollow cavities + woody low-pass damping (bamboo rainstick at low TONAL)
 *
 * 6 completely orthogonal knobs:
 *   K1 TONE  : 0% (8 o'clock) = dark & pure pitched material resonance
 *              <-> 100% (4 o'clock) = bright with percussive attack & per-body FM / ring-shatter / wavefold
 *   K2 PITCH : Pitch spread ONLY — 0% = strictly root note (1.0x), 100% = full 8-mode per-body tuning:
 *                ICE=Golden sqrt(phi) spiral, METAL=Chladni plate modes, CRYSTAL=Pure Tonal Just add9,
 *                GLASS=Bohlen-Pierce tritave, WOOD=Javanese Pelog
 *   K3 SCATR : Non-pitch scatter — per-drop tonality, envelope duration, micro-detune, velocity & tiny drop shapes
 *   K4 FLOW  : Organic stochastic drop pacing & pattern regimes (0.7..25 Hz)
 *   KS ENV   : Merged V-shaped single-knob envelope:
 *                100% (4 o'clock)   = shortest attack (~1.2 ms) + max decay (~1.56 s)
 *                100% -> 50% (noon) = shortest attack, decay shrinks to minimal click (~10 ms) at 50%
 *                50% -> 0% (8 o'clk)= symmetric triangle (attack == decay), growing to ~480 ms rise + fall at 0%
 *   KA BODY  : Continuous 0..100% morph across ICE -> METAL -> CRYSTAL -> GLASS -> WOOD
 *
 * Unconditionally stable & ultra-light on AC7911B FPU:
 *   - Pure-register 32-bit phase -> sine polynomial (rains_sin32 / rains_sin32_fast): ZERO SPI-Flash LUT
 *     reads, ZERO cache thrashing when running Unison X3 alongside raintree, ringy, and reverb!
 *   - 4 parallel micro-droplets/voice (12 simultaneous drops in Unison X3), 4 specialized register-only
 *     inner loops (1-sine tail fast-path, 2-sine tonal, 2-sine PM, 3-sine shatter + fold), cached flow LFO.
 *   - Sample-accurate steal_fade handoff on voice steals -> ZERO step-discontinuity crackles at high FLOW!
 * Strict single-precision float only (no double literals/calls, no 64-bit mul beside load). */
#pragma once
#include <stdint.h>
#include "fastmath.h"

#define RAINS_N_DROPS   4
#define RAINS_N_BODIES  5
#define RAINS_Q_LEN     8
#define RAINS_EV_LEN    8

typedef struct {
    uint32_t p1, dp1, dp1_tgt; /* carrier 32-bit phase, step & ICE/WOOD glide target step */
    uint32_t p2, dp2;          /* modulator / overtone 32-bit phase & step */
    float chirp_a;             /* per-block ICE/WOOD pitch-glide coefficient */
    float env1, r1_blk;        /* carrier amplitude envelope & per-block decay multiplier */
    float env2, r2_blk;        /* modulator amplitude envelope & per-block decay multiplier */
    float fm_idx;              /* percussive/atonal phase-mod index (in Q12 cycle units!) */
    float rm_amt;              /* zero-pitch-bend 3rd-partial inharmonic ring-shatter (TONE > 45%) */
    float ov_mix;              /* additive overtone balance */
    float ov_atk, ov_atk_a;    /* CRYSTAL slow high-harmonic shimmer bloom (stepped per block) */
    float atk_step, vel;       /* 2-stage linear attack step (>0 while rising to vel) -> exp decay */
    float gain;                /* droplet output gain */
    float fold_idx;            /* sinusoidal wavefold scale (0 = bypass, >960 = folding!) */
    float last_y;              /* exact last output sample of this drop (for click-free voice-steal fade!) */
    uint8_t active;
} rains_drop_t;

/* Pre-scheduled lookahead drop: visual launches from sky immediately, audio rings exactly eta_s later on impact! */
typedef struct {
    float eta_s;
    float r_a, r_b, r_c, r_d;
    float u_bias;
    uint8_t active;
} rains_sched_t;

typedef struct {
    float u;       /* exact target horizontal position [0..1] */
    float tonal;   /* exact per-drop purity [0..1] (1=pure, 0=shattered) */
    float rel;     /* exact per-drop visual length [0..1] */
    float lead_s;  /* exact seconds until audio impact (0.0f = immediate key-down surface hit) */
} rains_ev_t;

typedef struct {
    rains_drop_t drops[RAINS_N_DROPS];
    rains_sched_t q[RAINS_Q_LEN];
    rains_ev_t ev_ring[RAINS_EV_LEN];
    float note_f;
    float last_note_f;
    float f0_cache;            /* cached Hz for note_f (avoids fm_exp2f every 0.54 ms block!) */
    float k[4];                /* 0=TONE (0=dark/pure..1=bright/attack), 1=PITCH, 2=SCATR, 3=FLOW */
    float env;                 /* SELECT: V-envelope (0%=long tri, 50%=click, 100%=crisp max decay) */
    float body;                /* KA: 0..1 continuous morph (0=ICE, 0.25=METAL, 0.50=CRYSTAL, 0.75=GLASS, 1.0=WOOD) */
    uint8_t rr_idx;            /* round-robin steal cursor */
    uint8_t burst;             /* organic doublet-cluster burst counter */
    uint8_t immediate_hit;     /* 1 on note-on -> 0 ms audio latency first splash! */
    uint8_t q_active;          /* number of active entries in q[] (0 -> skip loop in 1 branch!) */
    uint8_t flow_div;          /* 16-block divider for slow gust/flurry flow LFO cache */
    uint32_t rng;              /* fast xorshift32 PRNG */
    float trig_acc;            /* stochastic Poisson trigger accumulator */
    float trig_next;           /* randomized next inter-arrival threshold (breaks clock/arp regularity!) */
    float rate_hz;             /* cached modulated flow rate (refreshed every ~8.7 ms) */
    float u_bias;              /* cached modulated flow u_bias (refreshed every ~8.7 ms) */
    float phys_t;              /* organic gust/flurry modulation clock (seconds) */
    float wood_lp;             /* WOOD dark LPF / ICE frost HPF shared 1-pole state */
    float steal_fade;          /* click-free smooth exponential handoff when a drop slot is stolen at high FLOW */
    float bus_gain;            /* smooth active-energy headroom auto-gain (1.0 sparse -> scales cleanly at high FLOW) */
    float dc_x, dc_y;          /* 1-pole DC blocker */
    volatile uint32_t ev_seq;  /* monotonic lock-free visual event cursor */
} osc_rains_t;

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define RAINS_MINSIZE __attribute__((minsize, noinline))
#endif
#endif
#ifndef RAINS_MINSIZE
#define RAINS_MINSIZE
#endif

/* 8-mode pitch ratios (Q8.8: ratio * 256) in morph order: ICE, METAL, CRYSTAL, GLASS, WOOD.
 * Only CRYSTAL uses normal tonal harmonic pitches; the other 4 bodies use distinct non-tempered palettes! */
static const uint16_t RAINS_RATIOS[RAINS_N_BODIES][8] = {
    /* 0 ICE:     Golden sqrt(phi) spiral (1.00, 1.27, 1.62, 2.06, 2.62, 3.33, 4.24, 5.39) */
    { 256, 325, 415, 527, 671, 852, 1085, 1380 },
    /* 1 METAL:   Chladni plate modes (1.00, 1.59, 2.14, 2.30, 2.65, 2.92, 3.50, 4.06) */
    { 256, 407, 548, 589, 678, 748, 896, 1039 },
    /* 2 CRYSTAL: Pure Tonal Just add9 (1.00, 1.50, 2.00, 2.25, 2.50, 3.00, 4.00, 5.00) */
    { 256, 384, 512, 576, 640, 768, 1024, 1280 },
    /* 3 GLASS:   Bohlen-Pierce tritave 3^(k/13) (1.00, 1.18, 1.40, 1.65, 1.96, 2.32, 2.75, 3.00) */
    { 256, 302, 358, 422, 502, 594, 704, 768 },
    /* 4 WOOD:    Javanese Pelog (1.00, 1.08, 1.24, 1.50, 1.63, 1.98, 2.15, 2.48) */
    { 256, 276, 317, 384, 417, 507, 550, 635 }
};

/* Second-partial / FM modulator ratio per material (Q8.8) */
static const uint16_t RAINS_OV_RATIO[RAINS_N_BODIES] = {
    504, /* 0 ICE:     1.97x brittle frost overtone */
    706, /* 1 METAL:   2.76x clangorous FM modulator */
    512, /* 2 CRYSTAL: 2.00x pure octave shimmer bloom (no phantom 5th!) */
    660, /* 3 GLASS:   2.58x wineglass rim partial */
    640  /* 4 WOOD:    2.50x fast-damping woody overtone */
};

/* Register pitch multiplier per material (Q8.8, strictly octaves of root!): ICE +1 oct, WOOD -1 oct */
static const uint16_t RAINS_REG_MUL[RAINS_N_BODIES] = {
    512, /* 0 ICE:     2.00x (+1 octave crisp frost) */
    256, /* 1 METAL:   1.00x (root) */
    256, /* 2 CRYSTAL: 1.00x (root) */
    256, /* 3 GLASS:   1.00x (root) */
    128  /* 4 WOOD:    0.50x (-1 octave deep dark woody!) */
};

/* Pure-register C1 parabolic sine (~4 cycles, ZERO Flash/RAM loads) for FM modulators, ring-shatter & wavefold */
static inline float rains_sin32_fast(uint32_t p)
{
    float x = (float)(int32_t)p * (1.0f / 2147483648.0f);
    return 4.0f * x * (1.0f - fm_fabsf(x));
}

/* Pure-register -60 dB sine (~7 cycles, ZERO Flash/RAM loads) for clean tonal carriers */
static inline float rains_sin32(uint32_t p)
{
    float y = rains_sin32_fast(p);
    return y * (0.775f + 0.225f * fm_fabsf(y));
}

/* Register-only Buchla sinusoidal wavefolder (Q12 cycle scale: 4096 = 1 full cycle, zero int32 overflow!) */
static inline float rains_sin_fold(float sig, float scale_q12)
{
    return rains_sin32_fast((uint32_t)(int32_t)(sig * scale_q12) << 20);
}

static inline float rains_rad_sin(float rad)
{
    return rains_sin32_fast((uint32_t)(int32_t)(rad * 651.8986469f) << 20);
}

static inline float rains_tri_w(float bf, float center)
{
    float d = fm_fabsf(bf - center);
    return d < 1.0f ? (1.0f - d) : 0.0f;
}

static inline float rains_q8_lerp(uint16_t a, uint16_t b, float m)
{
    return ((float)a + ((float)b - (float)a) * m) * (1.0f / 256.0f);
}

static inline float rains_rand01(uint32_t *st)
{
    uint32_t x = *st;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *st = x;
    return (float)(x & 0xFFFFu) * (1.0f / 65536.0f);
}

static inline float rains_soft_clip(float y)
{
    /* Linear inside [-0.78, +0.78]; division-free C1 cubic safety ceiling smoothly saturating to +-0.94 */
    if (y > 0.78f) {
        float e = (y - 0.78f) * (1.0f / 0.48f);
        if (e >= 1.0f) return 0.94f;
        return 0.78f + 0.16f * (1.5f * e - 0.5f * e * e * e);
    }
    if (y < -0.78f) {
        float e = (-0.78f - y) * (1.0f / 0.48f);
        if (e >= 1.0f) return -0.94f;
        return -0.78f - 0.16f * (1.5f * e - 0.5f * e * e * e);
    }
    return y;
}

static RAINS_MINSIZE void osc_rains_init(osc_rains_t *s, uint32_t seed)
{
    int i;
    for (i = 0; i < RAINS_N_DROPS; i++) {
        s->drops[i].p1 = s->drops[i].p2 = 0u;
        s->drops[i].env1 = s->drops[i].env2 = 0.0f;
        s->drops[i].atk_step = s->drops[i].vel = 0.0f;
        s->drops[i].last_y = 0.0f;
        s->drops[i].active = 0u;
    }
    for (i = 0; i < RAINS_Q_LEN; i++) s->q[i].active = 0u;
    s->note_f = 60.0f;
    s->last_note_f = -999.0f;
    s->f0_cache = 261.6256f;
    s->k[0] = 0.35f; s->k[1] = 0.55f; s->k[2] = 0.55f; s->k[3] = 0.40f;
    s->env = 0.78f;  /* 78% = crisp short attack + lush percussive decay (50%=click, 0%=long triangle) */
    s->body = 0.50f; /* 50% = CRYSTAL */
    s->rr_idx = 0u;
    s->burst = 0u;
    s->immediate_hit = 0u;
    s->q_active = 0u;
    s->flow_div = 15u;
    s->rng = seed ? seed : 0x5241494Eu;
    s->trig_acc = 0.0f;
    s->trig_next = 0.65f;
    s->rate_hz = 4.5f;
    s->u_bias = 0.5f;
    s->phys_t = 0.0f;
    s->wood_lp = 0.0f;
    s->steal_fade = 0.0f;
    s->bus_gain = 1.0f;
    s->dc_x = s->dc_y = 0.0f;
    s->ev_seq = 0u;
}

static RAINS_MINSIZE void osc_rains_set_params(osc_rains_t *s, float k0, float k1, float k2, float k3,
                                               float env, float body01)
{
    float nk3 = fm_clampf(k3, 0.0f, 1.0f);
    if (nk3 != s->k[3]) s->flow_div = 15u; /* refresh cached rate_hz immediately on FLOW knob turn */
    s->k[0] = fm_clampf(k0, 0.0f, 1.0f);
    s->k[1] = fm_clampf(k1, 0.0f, 1.0f);
    s->k[2] = fm_clampf(k2, 0.0f, 1.0f);
    s->k[3] = nk3;
    s->env = fm_clampf(env, 0.0f, 1.0f);
    s->body = fm_clampf(body01, 0.0f, 1.0f);
}

static inline void osc_rains_set_note(osc_rains_t *s, float note_f)
{
    s->note_f = note_f;
}

static RAINS_MINSIZE void osc_rains_trigger(osc_rains_t *s, float note_f)
{
    int i;
    s->note_f = note_f;
    for (i = 0; i < RAINS_Q_LEN; i++) s->q[i].active = 0u;
    s->q_active = 0u;
    s->flow_div = 15u;
    /* Immediate 0 ms tactile splash on note-on, plus pre-scheduled falling follow-up drops! */
    s->immediate_hit = 1u;
    s->burst = (s->k[3] < 0.25f) ? 0u : 1u;
    s->trig_acc = 0.0f;
    s->trig_next = 0.28f + rains_rand01(&s->rng) * 0.36f;
}

static inline float rains_lead_time(const osc_rains_t *s)
{
    if (s->body < 0.14f && s->env < 0.45f) return 0.72f; /* drifting snowflakes on ICE (left of noon) */
    {
        float tri = (s->env < 0.50f) ? (0.50f - s->env) * 2.0f : 0.0f;
        return 0.34f + tri * 0.24f; /* crisp 340 ms percussive -> smooth 580 ms triangle swell */
    }
}

static inline void rains_push_ev(osc_rains_t *s, float u, float ti, float ri, float lead_s)
{
    uint32_t seq = s->ev_seq;
    rains_ev_t *ev = &s->ev_ring[seq & (RAINS_EV_LEN - 1u)];
    ev->u = u;
    ev->tonal = ti;
    ev->rel = ri;
    ev->lead_s = lead_s;
    __asm__ volatile("" ::: "memory");
    s->ev_seq = seq + 1u;
}

static RAINS_MINSIZE float rains_dot5(const float w[RAINS_N_BODIES], const float c[RAINS_N_BODIES])
{
    float s = 0.0f;
    int i;
    for (i = 0; i < RAINS_N_BODIES; i++) s += w[i] * c[i];
    return s;
}

static RAINS_MINSIZE void rains_fire_drop(osc_rains_t *s, float f0, float inv_sr,
                                          float r_a, float r_b, float r_c, float r_d, float u_bias)
{
    static const float C_TAU[5]    = { -0.16f, 0.22f, 0.32f, 0.16f, -0.55f };
    static const float C_SH_TAU[5] = {  0.28f, 0.00f, 0.10f, 0.22f,  0.34f };
    static const float C_RAT0[5]   = {  4.80f, 3.17f, 2.85f, 3.70f,  1.38f };
    static const float C_RATC[5]   = {  3.90f, 3.45f, 2.40f, 3.10f,  0.95f };
    static const float C_RATS[5]   = {  1.80f, 2.10f, 1.35f, 1.50f,  0.35f };
    static const float C_PERC[5]   = {  0.025f, 0.055f, 0.040f, 0.022f, 0.018f };
    static const float C_FM[5]     = {  0.48f, 1.00f, 0.62f, 0.38f,  0.46f };
    static const float C_RM[5]     = {  0.98f, 0.86f, 0.82f, 0.94f,  0.58f };
    static const float C_OV_T[5]   = {  0.12f, 0.22f, 0.46f, 0.00f, -0.16f };
    static const float C_OV_C[5]   = {  0.18f, 0.00f, 0.00f, 0.22f,  0.28f };
    /* K1 TONE inverted: 0% = dark & pure (tonal_base=1.0), 100% = bright with attack & shatter (tonal_base=0.0) */
    float tonal_base = 1.0f - s->k[0], pitch_spread = s->k[1], scatr = s->k[2], env = s->env;
    float bf = s->body * 4.0f;
    int b0 = (int)bf;
    float bm, w[RAINS_N_BODIES];
    /* Arch-gated scatter via K3 SCATR: 0% TONE stays pure; 100% TONE stays 100% shattered/bright */
    float ti = fm_clampf(tonal_base + (r_a - 0.5f) * 5.8f * scatr * tonal_base * (1.0f - tonal_base), 0.0f, 1.0f);
    float chaos = 1.0f - ti;
    float shatter = fm_clampf((0.55f - ti) * (1.0f / 0.55f), 0.0f, 1.0f);
    float tau_mul = fm_clampf(1.0f + (r_b - 0.5f) * 1.15f * scatr, 0.35f, 1.65f);
    float env_len = fm_fabsf(env - 0.50f) * 2.0f;
    float pitch_u = fm_clampf(r_c + (u_bias - 0.5f) * 0.65f, 0.0f, 1.0f);
    int slot = -1, i, mode_idx;
    rains_drop_t *d;
    float ratio, ov_rat, freq, freq2, atk_s, dec_s, ov_tau, tri_w, vel, fold_drv, mat_tau;
    float hz_to_u32 = inv_sr * 4294967296.0f;

    if (b0 >= RAINS_N_BODIES - 1) { b0 = RAINS_N_BODIES - 2; bm = 1.0f; }
    else { bm = bf - (float)b0; }
    for (i = 0; i < RAINS_N_BODIES; i++) w[i] = rains_tri_w(bf, (float)i);

    /* Prefer inactive slot, otherwise steal quietest active drop (protect rising triangle attacks!) */
    for (i = 0; i < RAINS_N_DROPS; i++) if (!s->drops[i].active) { slot = i; break; }
    if (slot < 0) {
        float min_e = 1e9f;
        for (i = 0; i < RAINS_N_DROPS; i++) {
            float sc_e = (s->drops[i].atk_step > 0.0f) ? s->drops[i].vel : s->drops[i].env1;
            if (sc_e < min_e) { min_e = sc_e; slot = i; }
        }
    }
    d = &s->drops[slot < 0 ? 0 : slot];
    /* Capture exact last sample of stolen drop into steal_fade -> smooth exponential handoff (zero step pops!) */
    if (d->active) s->steal_fade = fm_clampf(s->steal_fade + d->last_y, -0.85f, 0.85f);
    d->last_y = 0.0f;

    /* K2 PITCH: strictly root (mode 0 = 1.0x) at PITCH=0%, expanding across modes 0..7 as PITCH rises */
    mode_idx = (int)(pitch_u * pitch_spread * 7.99f);
    if (mode_idx < 0) mode_idx = 0;
    if (mode_idx > 7) mode_idx = 7;
    ratio = rains_q8_lerp(RAINS_RATIOS[b0][mode_idx], RAINS_RATIOS[b0 + 1][mode_idx], bm)
          * rains_q8_lerp(RAINS_REG_MUL[b0], RAINS_REG_MUL[b0 + 1], bm);
    ov_rat = rains_q8_lerp(RAINS_OV_RATIO[b0], RAINS_OV_RATIO[b0 + 1], bm);
    /* K3 SCATR micro-detune only (~+-22c max tonal, wider when shattered): zero interval jumps at PITCH=0%! */
    ratio *= 1.0f + (r_d - 0.5f) * (0.003f + (0.024f + 0.014f * (w[1] + w[0]) + 0.14f * shatter) * scatr);

    freq = fm_clampf(f0 * ratio, 55.0f, 13500.0f);

    /* Merged V-shaped KS ENV:
     *   100% -> 50%: shortest attack (~1.2 ms), decay shrinks from max (~1.56 s) down to click (~10 ms)
     *   50%  -> 0% : symmetric triangle (attack == decay), growing from ~10 ms up to ~480 ms rise + fall */
    mat_tau = 1.0f + rains_dot5(w, C_TAU);
    if (env >= 0.50f) {
        float d01 = (env - 0.50f) * 2.0f;
        atk_s = 0.0012f;
        dec_s = (0.010f + d01 * d01 * 1.55f) * tau_mul * mat_tau;
        tri_w = 0.0f;
    } else {
        float t01 = (0.50f - env) * 2.0f;
        float tri_s = (0.010f + t01 * t01 * 0.48f) * tau_mul * (0.65f + 0.35f * mat_tau);
        atk_s = tri_s;
        dec_s = tri_s;
        tri_w = t01;
    }
    /* Per-body low-TONAL decay shaping: crisp brittle ICE/GLASS grains & dry WOOD bamboo seeds */
    if (shatter > 0.25f) {
        float sh_tau = 1.0f - shatter * rains_dot5(w, C_SH_TAU);
        if (env_len < 0.35f) sh_tau *= (1.0f - 0.24f * shatter);
        dec_s *= sh_tau;
    }
    if (dec_s < 0.009f) dec_s = 0.009f;
    if (atk_s < 0.0011f) atk_s = 0.0011f;

    /* ICE acoustic fracture chirp & WOOD low-TONAL hollow knock pitch-drop (classic woodblock/mushroom thump!) */
    d->dp1_tgt = (uint32_t)(freq * hz_to_u32);
    if (w[0] > 0.08f) {
        float f_hi = freq * (1.0f + (0.16f + 0.14f * chaos) * w[0] * (1.0f - 0.55f * tri_w));
        d->dp1 = (uint32_t)((f_hi > 15500.0f ? 15500.0f : f_hi) * hz_to_u32);
        d->chirp_a = 0.040f + 0.045f * chaos;
    } else if (w[4] > 0.15f && chaos > 0.12f) {
        float f_hi = freq * (1.0f + 0.26f * w[4] * chaos * (1.0f - 0.70f * tri_w));
        d->dp1 = (uint32_t)((f_hi > 15500.0f ? 15500.0f : f_hi) * hz_to_u32);
        d->chirp_a = 0.140f; /* crisp ~4 ms hollow woody knock pitch-drop */
    } else {
        d->dp1 = d->dp1_tgt;
        d->chirp_a = 0.0f;
    }

    /* Per-body modulator / overtone ratio at low TONAL:
     *   ICE: ultra-high glassy frost (4.8-10.5x) | METAL: clangorous (3.2-8.7x, unchanged!)
     *   CRYSTAL: sparkling quartz (2.9-6.6x)     | GLASS: brittle splinters (3.7-8.3x)
     *   WOOD: low hollow bamboo/seed knocks (1.4-2.7x) */
    if (chaos > 0.08f) {
        float tgt_rat = rains_dot5(w, C_RAT0) + r_c * rains_dot5(w, C_RATC) + shatter * rains_dot5(w, C_RATS);
        ov_rat += (tgt_rat - ov_rat) * chaos * 0.85f;
    } else if (w[3] > 0.4f && env_len > 0.50f && r_d > 0.55f) {
        ov_rat = 1.0055f + 0.004f * scatr;
    }
    freq2 = freq * ov_rat;
    if (freq2 > 15200.0f) freq2 = freq * (1.73f + 0.61f * r_c);
    d->dp2 = (uint32_t)(freq2 * hz_to_u32);

    {
        float body_ov = dec_s * (0.46f + 0.40f * w[2] + 0.22f * w[1] - 0.22f * w[4] + 0.32f * shatter * (w[1] + 0.6f * w[2]));
        float perc_ov = 0.012f + chaos * rains_dot5(w, C_PERC) + env_len * 0.045f;
        ov_tau = body_ov + (perc_ov - body_ov) * (3.2f * ti * (1.0f - ti));
        if (ov_tau < 0.006f) ov_tau = 0.006f;
    }

    d->r1_blk = fm_clampf(1.0f - ((tri_w > 0.05f ? 58.0f : 76.8f) * inv_sr) / dec_s, 0.20f, 0.9985f);
    d->r2_blk = fm_clampf(1.0f - (81.6f * inv_sr) / ov_tau, 0.12f, 0.9975f);

    /* K3 SCATR also scatters velocity dynamics (steady at SCATR=0%, lively 0.50..1.00 at SCATR=100%) */
    vel = (0.85f - 0.35f * scatr) + (0.15f + 0.35f * scatr) * r_d;
    d->p1 = 0u;
    d->p2 = (uint32_t)(r_a * 4294967296.0f);
    d->vel = vel;
    d->env1 = 0.0f;
    d->env2 = vel;
    d->atk_step = vel * (24.0f * inv_sr) / atk_s;

    /* Per-body low-TONAL synthesis balance (METAL unchanged at 1.0x; GLASS & WOOD bypass metallic wavefold!) */
    {
        float fm_sc  = rains_dot5(w, C_FM);
        float rm_sc  = rains_dot5(w, C_RM);
        float fld_sc = 0.22f * w[0] + 1.00f * w[1] + 0.42f * w[2]; /* 0.0 on GLASS & WOOD -> zero metallic fizz! */

        d->fm_idx = ((chaos * 0.85f + chaos * chaos * 2.55f) * fm_sc + w[1] * (0.55f + 0.55f * (1.0f - tri_w))) * 1024.0f;
        d->rm_amt = shatter * shatter * rm_sc;
        d->ov_mix = ti * (0.30f + rains_dot5(w, C_OV_T)) + (1.0f - ti) * rains_dot5(w, C_OV_C);

        fold_drv = (chaos * 0.95f + shatter * shatter * 3.55f) * fld_sc + w[1] * 1.25f;
        d->fold_idx = (fold_drv > 0.14f) ? ((1.0f + fold_drv) * 960.0f) : 0.0f;
    }

    if (w[2] > 0.15f && env_len > 0.25f && ti > 0.40f) {
        d->ov_atk = 0.12f;
        d->ov_atk_a = fm_clampf((24.0f * inv_sr) / (0.055f + 0.24f * env_len), 0.01f, 0.25f);
    } else {
        d->ov_atk = 1.0f;
        d->ov_atk_a = 0.0f;
    }

    {
        float click_boost = (env_len < 0.25f) ? (1.0f + (0.25f - env_len) * 1.1f) : 1.0f;
        float ov_norm = 1.0f / (1.0f + 0.35f * d->ov_mix);
        d->gain = (0.50f + 0.06f * w[4]) * (1.0f + 0.14f * shatter) * click_boost * ov_norm;
    }
    d->active = 1u;
}

static RAINS_MINSIZE void rains_schedule_drop(osc_rains_t *s, float f0, float inv_sr, float u_bias, int immediate)
{
    float r_a = rains_rand01(&s->rng), r_b = rains_rand01(&s->rng);
    float r_c = rains_rand01(&s->rng), r_d = rains_rand01(&s->rng);
    float tonal_base = 1.0f - s->k[0], pitch_spread = s->k[1], scatr = s->k[2];
    float env_len = fm_fabsf(s->env - 0.50f) * 2.0f;
    float ti = fm_clampf(tonal_base + (r_a - 0.5f) * 5.8f * scatr * tonal_base * (1.0f - tonal_base), 0.0f, 1.0f);
    float ri = fm_clampf(env_len * fm_clampf(1.0f + (r_b - 0.5f) * 1.15f * scatr, 0.35f, 1.65f), 0.04f, 1.0f);
    float u = fm_clampf(0.5f + (u_bias - 0.5f) * pitch_spread + (r_c - 0.5f) * (0.10f + 0.88f * pitch_spread), 0.03f, 0.97f);
    int i, slot = -1;

    if (!immediate && s->q_active < RAINS_Q_LEN) {
        for (i = 0; i < RAINS_Q_LEN; i++) if (!s->q[i].active) { slot = i; break; }
    }
    if (slot >= 0) {
        float lead_s = rains_lead_time(s);
        s->q[slot].eta_s = lead_s;
        s->q[slot].r_a = r_a; s->q[slot].r_b = r_b; s->q[slot].r_c = r_c; s->q[slot].r_d = r_d;
        s->q[slot].u_bias = u_bias;
        s->q[slot].active = 1u;
        s->q_active++;
        rains_push_ev(s, u, ti, ri, lead_s);
    } else {
        rains_fire_drop(s, f0, inv_sr, r_a, r_b, r_c, r_d, u_bias);
        rains_push_ev(s, u, ti, ri, 0.0f);
    }
}

static RAINS_MINSIZE void rains_refresh_flow_lfo(osc_rains_t *s)
{
    float flow = s->k[3];
    float rate_hz = 0.70f + flow * 7.5f + flow * flow * 16.5f;
    float u_bias = 0.5f;
    float pt = s->phys_t;

    if (flow > 0.62f) {
        float hi = (flow - 0.62f) * (1.0f / 0.38f);
        if (flow < 0.85f) {
            float g = 0.5f + 0.5f * rains_rad_sin(pt * 1.35f + 0.7f * rains_rad_sin(pt * 0.53f));
            rate_hz *= 0.45f + (0.65f + 0.75f * hi) * g * g;
            u_bias = 0.5f + 0.28f * rains_rad_sin(pt * 0.85f);
        } else {
            float sb = fm_fabsf(rains_rad_sin(pt * 3.8f + 0.9f * rains_rad_sin(pt * 1.1f)));
            rate_hz *= 0.32f + 1.48f * sb * sb;
            u_bias = 0.5f + 0.34f * rains_rad_sin(pt * 2.1f);
        }
    } else {
        rate_hz *= 0.78f + 0.44f * (0.5f + 0.5f * rains_rad_sin(pt * 0.92f));
    }
    s->rate_hz = rate_hz;
    s->u_bias = u_bias;
}

static inline void rains_step_flow(osc_rains_t *s, float f0, float inv_sr, float dt_blk)
{
    s->phys_t += dt_blk;
    if (s->phys_t > 3600.0f) s->phys_t -= 3600.0f;

    /* 1. Fire any pre-scheduled falling drops whose exact flight ETA just hit the decor! */
    if (s->q_active) {
        int j;
        for (j = 0; j < RAINS_Q_LEN; j++) {
            if (s->q[j].active) {
                s->q[j].eta_s -= dt_blk;
                if (s->q[j].eta_s <= 0.0f) {
                    s->q[j].active = 0u;
                    s->q_active--;
                    rains_fire_drop(s, f0, inv_sr, s->q[j].r_a, s->q[j].r_b,
                                    s->q[j].r_c, s->q[j].r_d, s->q[j].u_bias);
                }
            }
        }
    }

    /* 2. Refresh slow gust/flurry flow LFO only once every 16 blocks (~8.7 ms, zero Flash reads!) */
    if ((++s->flow_div & 15u) == 0u) rains_refresh_flow_lfo(s);

    /* 3. Key-down 0 ms immediate splash + lookahead scheduling for every subsequent falling drop */
    if (s->immediate_hit) {
        s->immediate_hit = 0u;
        rains_schedule_drop(s, f0, inv_sr, s->u_bias, 1);
    }
    if (s->burst > 0u) {
        s->burst--;
        rains_schedule_drop(s, f0, inv_sr, s->u_bias, 0);
        s->trig_acc = 0.0f;
        s->trig_next = 0.28f + rains_rand01(&s->rng) * 0.42f;
    } else {
        s->trig_acc += s->rate_hz * dt_blk;
        if (s->trig_acc >= s->trig_next) {
            float r = rains_rand01(&s->rng);
            float flow = s->k[3];
            s->trig_acc = 0.0f;
            s->trig_next = 0.22f + 2.13f * r * r;
            rains_schedule_drop(s, f0, inv_sr, s->u_bias, 0);
            if (flow > 0.35f && rains_rand01(&s->rng) < (flow - 0.30f) * 0.38f) {
                s->burst = 1u;
            }
        }
    }
}

/* Hot per-block DSP render: compiled at full -O2 (NEVER minsize!), ZERO SPI-Flash LUT reads,
 * pure-register sine/PM/ring-shatter/wavefold so Unison X3 + raintree + ringy + reverb never thrash cache! */
static __attribute__((noinline)) void osc_rains_render(osc_rains_t *__restrict s, float *__restrict out, int n, float sr)
{
    float inv_sr = (sr == 44100.0f) ? (1.0f / 44100.0f) : (1.0f / (sr > 1.0f ? sr : 44100.0f));
    float inv_n;
    float bf = s->body * 4.0f;
    float w_ice = rains_tri_w(bf, 0.0f);
    float w_met = rains_tri_w(bf, 1.0f);
    float w_woo = rains_tri_w(bf, 4.0f);
    int i, k;

    if (n > 24) n = 24;
    if (n <= 0) return;
    inv_n = (n == 24) ? (1.0f / 24.0f) : (1.0f / (float)n);

    if (s->note_f != s->last_note_f) {
        s->last_note_f = s->note_f;
        s->f0_cache = 440.0f * fm_exp2f((s->note_f - 69.0f) * (1.0f / 12.0f));
    }
    rains_step_flow(s, s->f0_cache, inv_sr, (float)n * inv_sr);

    /* Initialize block with smooth ~1.5 ms exponential handoff from any stolen drop slot (zero step pops!) */
    if (fm_fabsf(s->steal_fade) > 1e-4f) {
        float sf = s->steal_fade;
        for (i = 0; i < n; i++) {
            out[i] = sf;
            sf *= 0.968f;
        }
        s->steal_fade = (fm_fabsf(sf) > 1e-4f) ? sf : 0.0f;
    } else {
        for (i = 0; i < n; i++) out[i] = 0.0f;
    }

    /* Ultra-fast pure-register synthesis across 4 active micro-droplets (0 Flash data reads!) */
    float env_sum = 0.0f;
    for (k = 0; k < RAINS_N_DROPS; k++) {
        rains_drop_t *d = &s->drops[k];
        if (!d->active) continue;
        {
            uint32_t p1 = d->p1, dp1 = d->dp1;
            uint32_t p2 = d->p2, dp2 = d->dp2;
            float e1_0 = d->env1;
            float e1_1;
            float e2 = d->env2;
            float amp, amp_step, e_pk;
            float ova = d->ov_atk;
            float ovm;
            float fmi = d->fm_idx * e2;
            float rm = d->rm_amt;
            float fdrv = d->fold_idx;
            float y_last = 0.0f;

            /* 2-stage envelope: linear rise to vel (zero attenuation on slow triangles!), then exp decay */
            if (d->atk_step > 0.0f) {
                e1_1 = e1_0 + d->atk_step;
                if (e1_1 >= d->vel) { e1_1 = d->vel; d->atk_step = 0.0f; }
            } else {
                e1_1 = e1_0 * d->r1_blk;
            }
            amp = e1_0 * d->gain;
            amp_step = (e1_1 * d->gain - amp) * inv_n;

            /* Block-rate ICE/WOOD pitch-glide & CRYSTAL shimmer bloom */
            if (d->chirp_a > 0.0f) {
                int32_t diff = (int32_t)d->dp1_tgt - (int32_t)dp1;
                dp1 = (uint32_t)((int32_t)dp1 + (int32_t)((float)diff * d->chirp_a));
                d->dp1 = dp1;
            }
            if (d->ov_atk_a > 0.0f) {
                ova += d->ov_atk_a * (1.0f - ova);
                d->ov_atk = ova;
            }
            ovm = d->ov_mix * e2 * ova;
            e_pk = (e1_0 > e1_1 ? e1_0 : e1_1) * d->gain;
            env_sum += e_pk * (fdrv > 0.0f ? 1.05f : (rm > 0.25f ? (0.78f + 0.35f * ovm) : (1.0f + 0.55f * ovm)));

            if (rm > 0.01f && fdrv > 0.0f) {
                /* Tier 3a (METAL / CRYSTAL / light ICE): 3-partial PM + ring-shatter + Buchla sinusoidal wavefold */
                float rm_keep = 1.0f - rm;
                for (i = 0; i < n; i++) {
                    float s2, s1, sig;
                    p1 += dp1; p2 += dp2;
                    s2 = rains_sin32_fast(p2);
                    s1 = rains_sin32_fast(p1 + ((uint32_t)(int32_t)(fmi * s2) << 20));
                    s1 *= (rm_keep + rm * rains_sin32_fast(p1 + (p2 << 1)));
                    sig = s1 + s2 * ovm;
                    y_last = rains_sin_fold(sig, fdrv) * amp;
                    out[i] += y_last;
                    amp += amp_step;
                }
            } else if (rm > 0.01f) {
                /* Tier 3b (GLASS splinters & WOOD bamboo rainstick): clean unfolded PM + ring-shatter (0 metallic fold!) */
                float rm_keep = 1.0f - rm;
                for (i = 0; i < n; i++) {
                    float s2, s1;
                    p1 += dp1; p2 += dp2;
                    s2 = rains_sin32_fast(p2);
                    s1 = rains_sin32_fast(p1 + ((uint32_t)(int32_t)(fmi * s2) << 20));
                    s1 *= (rm_keep + rm * rains_sin32_fast(p1 + (p2 << 1)));
                    y_last = (s1 + s2 * ovm) * amp;
                    out[i] += y_last;
                    amp += amp_step;
                }
            } else if (fdrv > 0.0f) {
                /* Tier 2 (TONE 12..45% & METAL): 2-op PM + sinusoidal wavefold (no wasted ring-shatter sine!) */
                for (i = 0; i < n; i++) {
                    float s2, s1;
                    p1 += dp1; p2 += dp2;
                    s2 = rains_sin32_fast(p2);
                    s1 = rains_sin32_fast(p1 + ((uint32_t)(int32_t)(fmi * s2) << 20));
                    y_last = rains_sin_fold(s1 + s2 * ovm, fdrv) * amp;
                    out[i] += y_last;
                    amp += amp_step;
                }
            } else if (fmi > 8.0f) {
                /* Tier 1 (TONE 1..12%): lean 2-op PM without wavefold */
                for (i = 0; i < n; i++) {
                    float s2, s1;
                    p1 += dp1; p2 += dp2;
                    s2 = rains_sin32_fast(p2);
                    s1 = rains_sin32(p1 + ((uint32_t)(int32_t)(fmi * s2) << 20));
                    y_last = (s1 + s2 * ovm) * amp;
                    out[i] += y_last;
                    amp += amp_step;
                }
            } else if (ovm > 0.004f) {
                /* Tier 0b (pure dark tonal with active overtone): 2 register sines */
                for (i = 0; i < n; i++) {
                    p1 += dp1; p2 += dp2;
                    y_last = (rains_sin32(p1) + rains_sin32_fast(p2) * ovm) * amp;
                    out[i] += y_last;
                    amp += amp_step;
                }
            } else {
                /* Tier 0a (pure dark tonal decaying tail): 1 register sine fast-path! */
                for (i = 0; i < n; i++) {
                    p1 += dp1;
                    y_last = rains_sin32(p1) * amp;
                    out[i] += y_last;
                    amp += amp_step;
                }
            }

            d->p1 = p1; d->p2 = p2;
            d->env1 = e1_1;
            d->last_y = y_last;
            if (d->atk_step <= 0.0f) {
                d->env2 = e2 * d->r2_blk;
                if (e1_1 < 0.006f) { d->active = 0u; d->last_y = 0.0f; }
            }
        }
    }

    /* Smooth active-energy auto-gain + body tonal shaping + unified DC-block & soft-clipper */
    {
        float target_bg = (env_sum > 0.64f) ? (0.64f / (0.64f + (env_sum - 0.64f) * 0.92f)) : 1.0f;
        float bg0 = s->bus_gain;
        float bg1 = bg0 + (target_bg - bg0) * (target_bg < bg0 ? 0.50f : 0.03f);
        float bg_step = (bg1 - bg0) * inv_n;
        float bg = bg0;
        float dcx = s->dc_x, dcy = s->dc_y, wlp = s->wood_lp;
        s->bus_gain = bg1;

        if (w_met > 0.08f) {
            float m_drv = (1.0f + 1.35f * w_met) * 1024.0f;
            float m_mix = w_met * 0.48f;
            for (i = 0; i < n; i++) {
                float x = out[i] * (0.76f * bg);
                float fx = rains_sin_fold(x, m_drv) * 0.64f;
                bg += bg_step;
                out[i] = x + (fx - x) * m_mix;
            }
            wlp = out[n - 1];
        } else if (w_woo > 0.05f) {
            /* Warm woody body LPF: dark & muted at TONE=0%, opens gently at TONE=100% for crisp bamboo rainstick */
            float wlp_a = 1.0f - (0.80f - 0.24f * s->k[0]) * w_woo;
            for (i = 0; i < n; i++) {
                float x = out[i] * (0.86f * bg);
                bg += bg_step;
                wlp += wlp_a * (x - wlp);
                out[i] = wlp;
            }
        } else if (w_ice > 0.08f && s->k[0] > 0.28f) {
            /* Airy frosty high-pass brilliance on ICE at high TONE: crisp freezing sleet & ice crackle! */
            float hp_mix = w_ice * (s->k[0] - 0.28f) * 0.95f;
            for (i = 0; i < n; i++) {
                float x = out[i] * (0.92f * bg);
                bg += bg_step;
                wlp += 0.34f * (x - wlp);
                out[i] = x - wlp * hp_mix;
            }
        } else {
            for (i = 0; i < n; i++) {
                out[i] *= (0.86f * bg);
                bg += bg_step;
            }
            wlp = out[n - 1];
        }
        for (i = 0; i < n; i++) {
            float x = out[i];
            float y = x - dcx + 0.995f * dcy;
            dcx = x; dcy = y;
            out[i] = rains_soft_clip(y);
        }
        s->wood_lp = wlp;
        s->dc_x = dcx;
        s->dc_y = dcy;
    }
}
