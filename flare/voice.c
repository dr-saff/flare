/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#include "voice.h"
#include "lxr_dsp.h"
#include "fastmath.h"
#include "plaits_voice.h"
#include "rings_dsp.h"
#include "osc_riftia.h"
#include "osc_swarmz.h"
#include "osc_rains.h"
#define OSC_DRYAD_EXTERN
#define OSC_DRYAD_IMPL
#include "osc_dryad.h"
#include "osc_tryad.h"

sample_bank_t g_sbank;
voice_viz_t   g_vviz;

/* Shared 72 KB 16-byte-aligned engine arena across all 8 tracks */
#define TRACK_ARENA_BYTES (72u * 1024u)
static uint8_t track_arena[TRACK_ARENA_BYTES] __attribute__((aligned(16)));

typedef struct {
    uint8_t  valid;
    int8_t   tune;
    uint8_t  k[4];
    uint8_t  sub;
    uint8_t  cutoff, reso, decay, drive;
    uint8_t  level, send_a, send_b;
    int8_t   pan;
    uint8_t  lfo_rate;
    int8_t   lfo_depth;
} trk_lock_state_t;

typedef struct {
    void    *eng;
    uint32_t eng_bytes;
    uint8_t  cur_mch;
    uint8_t  cur_sub;
    uint8_t  gate;
    uint8_t  sounding;
    float    note_f;
    float    vel;
    float    env_amp;
    float    env_amp_mul;
    float    env_atk_rate;
    uint8_t  in_atk;
    float    choke_gain;
    /* Per-track ZDF SVF (2 cascaded stages for LP24) */
    float    s1_ic1, s1_ic2;
    float    s2_ic1, s2_ic2;
    float    crush_hold, crush_cnt;
    /* Per-track LFO */
    float    lfo_ph;
    float    lfo_val;
    float    lfo_sh;
    uint32_t rng;
    /* Active step P-Lock snapshot */
    trk_lock_state_t lk;
} trk_rt_t;

static trk_rt_t trk_rt[N_TRACKS];
static uint32_t g_arena_used;

static inline float fl_clamp(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline float fl_tanh(float x)
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

static inline uint32_t align16(uint32_t n) { return (n + 15u) & ~15u; }

static uint32_t mch_need_bytes(uint8_t mch)
{
    switch (mch) {
    case MCH_LXR_DRUM:
    case MCH_LXR_SNARE:
    case MCH_LXR_FM:
    case MCH_LXR_CYM:   return align16((uint32_t)sizeof(lxr_voice_t));
    case MCH_SAMPLE:    return align16((uint32_t)sizeof(sample_voice_t));
    case MCH_RIFTIA:    return align16((uint32_t)sizeof(osc_riftia_t));
    case MCH_SWARMZ:    return align16((uint32_t)sizeof(osc_swarmz_t));
    case MCH_RAINS:     return align16((uint32_t)sizeof(osc_rains_t));
    case MCH_DRYAD:     return align16((uint32_t)sizeof(dryad_t));
    case MCH_TRYAD:     return align16((uint32_t)sizeof(tryad_t));
    case MCH_RINGY:     return align16((uint32_t)PLAITS_VOICE_BYTES);
    default:            return 3072u; /* curated 7 Plaits engines each verified <= 3072 B by static_assert */
    }
}

static int mch_to_plaits(uint8_t mch)
{
    switch (mch) {
    case MCH_PL_BD:    return PLAITS_BASS_DRUM;
    case MCH_PL_SD:    return PLAITS_SNARE_DRUM;
    case MCH_PL_HH:    return PLAITS_HI_HAT;
    case MCH_PL_FM:    return PLAITS_FM;
    case MCH_PL_NOISE: return PLAITS_NOISE;
    case MCH_PL_MODAL: return PLAITS_MODAL;
    default:           return PLAITS_VIRTUAL_ANALOG;
    }
}

static int mch_is_plaits(uint8_t mch)
{
    return mch == MCH_PL_BD || mch == MCH_PL_SD || mch == MCH_PL_HH ||
           mch == MCH_PL_FM || mch == MCH_PL_NOISE || mch == MCH_PL_MODAL ||
           mch == MCH_PL_VA;
}

static int mch_is_lxr(uint8_t mch)
{
    return mch == MCH_LXR_DRUM || mch == MCH_LXR_SNARE ||
           mch == MCH_LXR_FM || mch == MCH_LXR_CYM;
}

static uint8_t mch_to_lxr_kind(uint8_t mch)
{
    if (mch == MCH_LXR_SNARE) return LXR_KIND_SNARE;
    if (mch == MCH_LXR_FM)    return LXR_KIND_FM;
    if (mch == MCH_LXR_CYM)   return LXR_KIND_CYM;
    return LXR_KIND_DRUM;
}

static void init_track_engine(int t, uint8_t mch, uint8_t sub)
{
    trk_rt_t *r = &trk_rt[t];
    r->cur_mch = mch;
    r->cur_sub = sub;
    if (!r->eng) return;
    if (mch_is_lxr(mch)) {
        lxr_voice_init((lxr_voice_t *)r->eng, mch_to_lxr_kind(mch), 0x4C585200u + (uint32_t)t * 97u);
    } else if (mch == MCH_SAMPLE) {
        memset(r->eng, 0, sizeof(sample_voice_t));
    } else if (mch == MCH_RIFTIA) {
        osc_riftia_init((osc_riftia_t *)r->eng);
    } else if (mch == MCH_SWARMZ) {
        osc_swarmz_init((osc_swarmz_t *)r->eng);
    } else if (mch == MCH_RAINS) {
        osc_rains_init((osc_rains_t *)r->eng, 0x5241494Eu + (uint32_t)t * 131u);
    } else if (mch == MCH_DRYAD) {
        dryad_init((dryad_t *)r->eng, 0x44525941u + (uint32_t)t * 53u);
    } else if (mch == MCH_TRYAD) {
        tryad_init((tryad_t *)r->eng, 0x54525941u + (uint32_t)t * 71u);
    } else if (mch == MCH_RINGY) {
        rings_voice_init(r->eng, (int)(sub % N_RINGS_MODEL));
    } else if (mch_is_plaits(mch)) {
        plaits_voice_init(r->eng, r->eng_bytes);
        plaits_voice_set_engine(r->eng, mch_to_plaits(mch));
    }
}

static void rebuild_arena(const pattern_t *pat)
{
    uint32_t off = 0u;
    int t;
    for (t = 0; t < N_TRACKS; t++) {
        uint8_t mch = pat->trk[t].machine;
        uint32_t need = mch_need_bytes(mch);
        if (off + need > TRACK_ARENA_BYTES) {
            /* Graceful fallback to lean LXR Drum if user stacks too many heavy Ringy/Tryad tracks */
            mch = MCH_LXR_DRUM;
            need = mch_need_bytes(mch);
        }
        trk_rt[t].eng = track_arena + off;
        trk_rt[t].eng_bytes = need;
        trk_rt[t].sounding = 0;
        trk_rt[t].env_amp = 0.0f;
        off += need;
        init_track_engine(t, mch, pat->trk[t].sub);
    }
    g_arena_used = off;
    g_vviz.arena_used_kb = (uint8_t)((off + 1023u) >> 10);
    g_vviz.arena_total_kb = (uint8_t)(TRACK_ARENA_BYTES >> 10);
}

void voice_init(void)
{
    int t;
    memset(trk_rt, 0, sizeof(trk_rt));
    memset(&g_vviz, 0, sizeof(g_vviz));
    sample_bank_init(&g_sbank);
    for (t = 0; t < N_TRACKS; t++) {
        trk_rt[t].cur_mch = 255u;
        trk_rt[t].rng = 0x12345678u + (uint32_t)t * 2654435761u;
        trk_rt[t].choke_gain = 1.0f;
    }
}

void voice_sync_kit(const pattern_t *pat)
{
    int t, need_rebuild = 0;
    for (t = 0; t < N_TRACKS; t++) {
        if (trk_rt[t].cur_mch != pat->trk[t].machine || !trk_rt[t].eng) {
            need_rebuild = 1;
            break;
        }
        if (trk_rt[t].cur_mch == MCH_RINGY && trk_rt[t].cur_sub != pat->trk[t].sub) {
            trk_rt[t].cur_sub = pat->trk[t].sub;
            rings_voice_set_model(trk_rt[t].eng, (int)(pat->trk[t].sub % N_RINGS_MODEL));
        }
    }
    if (need_rebuild) rebuild_arena(pat);
}

static void load_step_locks(trk_lock_state_t *lk, const pattern_t *pat, int t, int step_idx)
{
    const track_cfg_t *c = &pat->trk[t];
    int8_t v;
    lk->valid = 1;
    lk->tune      = c->tune;
    lk->k[0]      = c->k[0]; lk->k[1] = c->k[1]; lk->k[2] = c->k[2]; lk->k[3] = c->k[3];
    lk->sub       = c->sub;
    lk->cutoff    = c->cutoff;
    lk->reso      = c->reso;
    lk->decay     = c->decay;
    lk->drive     = c->drive;
    lk->level     = c->level;
    lk->pan       = c->pan;
    lk->send_a    = c->send_a;
    lk->send_b    = c->send_b;
    lk->lfo_rate  = c->lfo_rate;
    lk->lfo_depth = c->lfo_depth;
    if (step_idx < 0) return;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_TUNE, &v))      lk->tune = v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_K1, &v))        lk->k[0] = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_K2, &v))        lk->k[1] = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_K3, &v))        lk->k[2] = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_K4, &v))        lk->k[3] = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_SUB, &v))       lk->sub = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_CUTOFF, &v))    lk->cutoff = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_RESO, &v))      lk->reso = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_DECAY, &v))     lk->decay = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_DRIVE, &v))     lk->drive = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_LEVEL, &v))     lk->level = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_PAN, &v))       lk->pan = v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_SEND_A, &v))    lk->send_a = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_SEND_B, &v))    lk->send_b = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_LFO_RATE, &v))  lk->lfo_rate = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_LFO_DEPTH, &v)) lk->lfo_depth = v;
}

void voice_trigger(int trk, const pattern_t *pat, float note_st, float vel01, int step_idx)
{
    if (trk < 0 || trk >= N_TRACKS) return;
    voice_sync_kit(pat);
    trk_rt_t *r = &trk_rt[trk];
    const track_cfg_t *c = &pat->trk[trk];
    if (!r->eng) return;

    /* Choke other tracks sharing the same non-zero choke group */
    if (c->choke != 0u) {
        int o;
        for (o = 0; o < N_TRACKS; o++) {
            if (o != trk && pat->trk[o].choke == c->choke && trk_rt[o].sounding) {
                trk_rt[o].choke_gain = 0.0f;
                trk_rt[o].sounding = 0;
                trk_rt[o].env_amp = 0.0f;
            }
        }
    }

    load_step_locks(&r->lk, pat, trk, step_idx);
    float n_st = note_st + (float)r->lk.tune;
    if (r->cur_mch == MCH_SAMPLE) {
        /* For SAMPLE, K1 is fine/coarse tune centered at 50 (-12..+12 st) */
        n_st += ((float)r->lk.k[0] - 50.0f) * 0.24f;
    }
    r->note_f = fl_clamp(n_st, 12.0f, 116.0f);
    r->vel = fl_clamp(vel01, 0.05f, 1.0f);
    r->gate = 1;
    r->sounding = 1;
    r->choke_gain = 1.0f;
    if (c->atk <= 2u) {
        r->in_atk = 0;
        r->env_amp = 1.0f;
    } else {
        float atk_s = 0.002f + ((float)c->atk * 0.01f) * ((float)c->atk * 0.01f) * 0.35f;
        r->env_atk_rate = 1.0f / (atk_s * 44100.0f);
        r->in_atk = 1;
        r->env_amp = 0.0f;
    }
    float dec01 = (float)r->lk.decay * 0.01f;
    float dec_s = 0.025f + dec01 * dec01 * 2.40f;
    r->env_amp_mul = 1.0f - (1.0f / (dec_s * 44100.0f));

    if (c->lfo_mode == LMODE_TRIG || c->lfo_mode == LMODE_ONE) {
        r->lfo_ph = 0.0f;
    } else if (c->lfo_mode == LMODE_HOLD) {
        r->lfo_sh = r->lfo_val;
    }

    float k0 = (float)r->lk.k[0] * 0.01f;
    float k1 = (float)r->lk.k[1] * 0.01f;
    float k2 = (float)r->lk.k[2] * 0.01f;
    float k3 = (float)r->lk.k[3] * 0.01f;

    if (mch_is_lxr(r->cur_mch)) {
        lxr_voice_t *lv = (lxr_voice_t *)r->eng;
        lxr_voice_set_params(lv, k0, k1, k2, k3);
        lxr_voice_trigger(lv, r->note_f, dec01, r->vel);
    } else if (r->cur_mch == MCH_SAMPLE) {
        sample_voice_trigger((sample_voice_t *)r->eng, &g_sbank, r->lk.sub, r->note_f, k1, k2, k3, r->vel);
    } else if (r->cur_mch == MCH_RIFTIA) {
        osc_riftia_set_params((osc_riftia_t *)r->eng, k0, k1, k2, k3, 0.25f, k3);
        osc_riftia_note_on((osc_riftia_t *)r->eng, r->note_f);
    } else if (r->cur_mch == MCH_SWARMZ) {
        osc_swarmz_set_params((osc_swarmz_t *)r->eng, k0, k1, k2, k3, 0.5f, k3);
        osc_swarmz_note_on((osc_swarmz_t *)r->eng, r->note_f);
    } else if (r->cur_mch == MCH_RAINS) {
        osc_rains_set_params((osc_rains_t *)r->eng, k0, k1, k2, k3, 0.7f, (float)(r->lk.sub % 5u) * 0.25f);
        osc_rains_trigger((osc_rains_t *)r->eng, r->note_f);
    } else if (r->cur_mch == MCH_DRYAD) {
        dryad_set_params((dryad_t *)r->eng, k0, k1, k2, k3, 0.25f, (float)(r->lk.sub % 5u) * 0.25f);
        dryad_trigger((dryad_t *)r->eng, r->note_f, r->vel);
    } else if (r->cur_mch == MCH_TRYAD) {
        tryad_set_params((tryad_t *)r->eng, k0, k1, k2, k3, 0.25f, k3);
        tryad_trigger((tryad_t *)r->eng, r->note_f, r->vel);
    } else if (r->cur_mch == MCH_RINGY) {
        rings_voice_set_params(r->eng, k0, k1, k2, k3);
        rings_voice_note_on(r->eng, r->note_f, r->vel);
    } else if (mch_is_plaits(r->cur_mch)) {
        plaits_voice_set_params(r->eng, k1, k2, k0);
        plaits_voice_note_on(r->eng, r->note_f);
    }
}

void voice_note_off(int trk)
{
    if (trk < 0 || trk >= N_TRACKS) return;
    trk_rt[trk].gate = 0;
    if (mch_is_plaits(trk_rt[trk].cur_mch) && trk_rt[trk].eng)
        plaits_voice_note_off(trk_rt[trk].eng);
}

void voice_panic(void)
{
    int t;
    for (t = 0; t < N_TRACKS; t++) {
        trk_rt[t].sounding = 0;
        trk_rt[t].gate = 0;
        trk_rt[t].env_amp = 0.0f;
        trk_rt[t].s1_ic1 = trk_rt[t].s1_ic2 = 0.0f;
        trk_rt[t].s2_ic1 = trk_rt[t].s2_ic2 = 0.0f;
        g_vviz.peak[t] = 0.0f;
    }
    g_vviz.active_mask = 0u;
}

static float lfo_step_block(trk_rt_t *r, const track_cfg_t *c, uint32_t n)
{
    float rate01 = (float)(r->lk.valid ? r->lk.lfo_rate : c->lfo_rate) * 0.01f;
    float hz = 0.08f * fm_exp2f(rate01 * 8.0f); /* 0.08 Hz .. 20.5 Hz */
    float prev = r->lfo_ph;
    r->lfo_ph += hz * ((float)n / 44100.0f);
    if (r->lfo_ph >= 1.0f) {
        if (c->lfo_mode == LMODE_ONE) {
            r->lfo_ph = 1.0f;
        } else {
            r->lfo_ph -= fm_floorf(r->lfo_ph);
            uint32_t x = r->rng * 1664525u + 1013904223u;
            r->rng = x;
            r->lfo_sh = (float)((int32_t)x >> 8) * (1.0f / 8388608.0f);
        }
    }
    (void)prev;
    float p = r->lfo_ph;
    float v = 0.0f;
    switch (c->lfo_wave) {
    case LW_SIN:  v = fm_sinf(p * FM_TWO_PI); break;
    case LW_TRI:  v = 1.0f - 4.0f * fm_fabsf(p - 0.5f); break;
    case LW_SAW:  v = 1.0f - 2.0f * p; break;
    case LW_RAMP: v = 2.0f * p - 1.0f; break;
    case LW_SQR:  v = p < 0.5f ? 1.0f : -1.0f; break;
    case LW_EXP:  v = (1.0f - p) * (1.0f - p) * 2.0f - 1.0f; break;
    default:      v = r->lfo_sh; break;
    }
    r->lfo_val = v;
    if (c->lfo_mode == LMODE_HOLD) v = r->lfo_sh;
    float depth = (float)(r->lk.valid ? r->lk.lfo_depth : c->lfo_depth) * 0.01f;
    return v * depth;
}

static inline float fl_finite(float x)
{
    if (!(x == x) || x > 8.0f || x < -8.0f) return 0.0f;
    return x;
}

static inline float apply_track_drive(float x, uint8_t dtype, float drv01, float drv_gain,
                                      float drv_inv_comp, float crush_step, float crush_q,
                                      float crush_inv_q, trk_rt_t *r)
{
    if (drv01 <= 0.01f) return x;
    if (dtype == DRV_CRUSH) {
        r->crush_cnt += 1.0f;
        if (r->crush_cnt >= crush_step) {
            r->crush_cnt -= crush_step;
            r->crush_hold = (float)(int32_t)(x * crush_q) * crush_inv_q;
        }
        return r->crush_hold;
    }
    float y = x * drv_gain;
    if (dtype == DRV_TUBE) {
        /* Warm asymmetric tube triode bias */
        y = fl_tanh(y + 0.18f * drv01) - 0.14f * drv01;
    } else if (dtype == DRV_BITE) {
        /* Hard fold / fuzz edge (division-free cubic wavefold) */
        float c = fl_clamp(y, -1.5f, 1.5f);
        y = fl_tanh(y * 1.4f) + 0.25f * drv01 * (c - 0.37f * c * c * c);
    } else {
        /* Tape soft saturation */
        y = fl_tanh(y);
    }
    return y * drv_inv_comp;
}

/* Scratch buffer off stack (Core 1 ISR only -> saves 1 KB stack) */
static float v_tmp[256];

void voice_render_block(const pattern_t *pat, int sel_trk,
                        float *dry_l, float *dry_r,
                        float *send_a_l, float *send_a_r,
                        float *send_b_l, float *send_b_r,
                        float *sc_mono, uint32_t n)
{
    uint32_t i;
    int t;
    if (n > 256u) n = 256u;
    voice_sync_kit(pat);

    for (i = 0; i < n; i++) {
        dry_l[i] = dry_r[i] = 0.0f;
        send_a_l[i] = send_a_r[i] = 0.0f;
        send_b_l[i] = send_b_r[i] = 0.0f;
        sc_mono[i] = 0.0f;
    }

    uint8_t active_mask = 0u;
    uint8_t sc_src = pat->fx.mst_sc_src;

    for (t = 0; t < N_TRACKS; t++) {
        trk_rt_t *r = &trk_rt[t];
        const track_cfg_t *c = &pat->trk[t];
        float lfo = lfo_step_block(r, c, n);

        /* Always allow sidechain tap on T1/T2 even when track is muted (ghost sidechain!) */
        int is_sc = (sc_src == SC_T1 && t == 0) ||
                    (sc_src == SC_T2 && t == 1) ||
                    (sc_src == SC_T1_T2 && (t == 0 || t == 1));
        if (!r->sounding || !r->eng || (c->muted && !is_sc)) {
            g_vviz.peak[t] *= 0.84f;
            if (t == sel_trk) {
                for (i = 0; i < 64u; i++) g_vviz.wave[i] *= 0.8f;
            }
            continue;
        }
        active_mask |= (uint8_t)(1u << t);

        /* Resolve effective parameters (base or active step P-lock + LFO) */
        const trk_lock_state_t *lk = &r->lk;
        float k0 = (float)(lk->valid ? lk->k[0] : c->k[0]) * 0.01f;
        float k1 = (float)(lk->valid ? lk->k[1] : c->k[1]) * 0.01f;
        float k2 = (float)(lk->valid ? lk->k[2] : c->k[2]) * 0.01f;
        float k3 = (float)(lk->valid ? lk->k[3] : c->k[3]) * 0.01f;
        float cut01 = (float)(lk->valid ? lk->cutoff : c->cutoff) * 0.01f;
        float res01 = (float)(lk->valid ? lk->reso   : c->reso) * 0.01f;
        float drv01 = (float)(lk->valid ? lk->drive  : c->drive) * 0.01f;
        float lvl01 = (float)(lk->valid ? lk->level  : c->level) * 0.01f;
        float pan   = (float)(lk->valid ? lk->pan    : c->pan) * 0.02f; /* -1..+1 */
        float sa01  = (float)(lk->valid ? lk->send_a : c->send_a) * 0.01f;
        float sb01  = (float)(lk->valid ? lk->send_b : c->send_b) * 0.01f;
        float tune_mod = 0.0f;

        switch (c->lfo_dest) {
        case LD_K1:     k0    = fl_clamp(k0 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_K2:     k1    = fl_clamp(k1 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_K3:     k2    = fl_clamp(k2 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_K4:     k3    = fl_clamp(k3 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_CUTOFF: cut01 = fl_clamp(cut01 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_RESO:   res01 = fl_clamp(res01 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_DRIVE:  drv01 = fl_clamp(drv01 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_LEVEL:  lvl01 = fl_clamp(lvl01 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_PAN:    pan   = fl_clamp(pan + lfo, -1.0f, 1.0f); break;
        case LD_SEND_A: sa01  = fl_clamp(sa01 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_SEND_B: sb01  = fl_clamp(sb01 + lfo * 0.5f, 0.0f, 1.0f); break;
        case LD_TUNE:   tune_mod = lfo * 12.0f; break;
        default: break;
        }

        /* Always clear scratch buffer before engine render */
        memset(v_tmp, 0, n * sizeof(float));

        /* 1. Render raw mono machine block (STRICT 24-sample chunking for 24-max engines!) */
        if (mch_is_lxr(r->cur_mch)) {
            lxr_voice_t *lv = (lxr_voice_t *)r->eng;
            lxr_voice_set_params(lv, k0, k1, k2, k3);
            lxr_voice_render(lv, v_tmp, n);
            if (!lv->active) r->sounding = 0;
        } else if (r->cur_mch == MCH_SAMPLE) {
            sample_voice_t *sv = (sample_voice_t *)r->eng;
            for (i = 0; i < n; i++) v_tmp[i] = sample_voice_step(sv);
            if (!sv->active) r->sounding = 0;
        } else if (r->cur_mch == MCH_RIFTIA) {
            osc_riftia_t *rf = (osc_riftia_t *)r->eng;
            uint32_t off = 0u;
            osc_riftia_set_params(rf, k0, k1, k2, k3, 0.25f, k3);
            if (tune_mod != 0.0f) osc_riftia_set_note(rf, r->note_f + tune_mod);
            while (off < n) {
                uint32_t ch = n - off;
                if (ch > 24u) ch = 24u;
                osc_riftia_render(rf, v_tmp + off, (int)ch, 44100.0f);
                off += ch;
            }
        } else if (r->cur_mch == MCH_SWARMZ) {
            osc_swarmz_t *sw = (osc_swarmz_t *)r->eng;
            uint32_t off = 0u;
            osc_swarmz_set_params(sw, k0, k1, k2, k3, 0.5f, k3);
            if (tune_mod != 0.0f) osc_swarmz_set_note(sw, r->note_f + tune_mod);
            while (off < n) {
                uint32_t ch = n - off;
                if (ch > 24u) ch = 24u;
                osc_swarmz_render(sw, v_tmp + off, (int)ch, 44100.0f);
                off += ch;
            }
        } else if (r->cur_mch == MCH_RAINS) {
            osc_rains_t *rn = (osc_rains_t *)r->eng;
            uint32_t off = 0u;
            osc_rains_set_params(rn, k0, k1, k2, k3, 0.7f, (float)((lk->valid ? lk->sub : c->sub) % 5u) * 0.25f);
            while (off < n) {
                uint32_t ch = n - off;
                if (ch > 24u) ch = 24u;
                osc_rains_render(rn, v_tmp + off, (int)ch, 44100.0f);
                off += ch;
            }
        } else if (r->cur_mch == MCH_DRYAD) {
            dryad_t *dr = (dryad_t *)r->eng;
            dryad_set_params(dr, k0, k1, k2, k3, 0.25f, (float)((lk->valid ? lk->sub : c->sub) % 5u) * 0.25f);
            dryad_render_osc(dr, v_tmp, n, 44100.0f);
        } else if (r->cur_mch == MCH_TRYAD) {
            tryad_t *tr = (tryad_t *)r->eng;
            tryad_set_params(tr, k0, k1, k2, k3, 0.25f, k3);
            tryad_render_osc(tr, v_tmp, n, 44100.0f);
        } else if (r->cur_mch == MCH_RINGY) {
            rings_voice_set_params(r->eng, k0, k1, k2, k3);
            if (tune_mod != 0.0f) rings_voice_set_note(r->eng, r->note_f + tune_mod);
            uint32_t off = 0u;
            while (off < n) {
                uint32_t ch = n - off;
                if (ch > RINGS_RENDER_BLOCK) ch = RINGS_RENDER_BLOCK;
                rings_voice_render(r->eng, v_tmp + off, ch);
                off += ch;
            }
        } else if (mch_is_plaits(r->cur_mch)) {
            plaits_voice_set_params(r->eng, k1, k2, k0);
            if (tune_mod != 0.0f) plaits_voice_set_note(r->eng, r->note_f + tune_mod);
            uint32_t off = 0u;
            while (off < n) {
                uint32_t ch = n - off;
                if (ch > PLAITS_RENDER_BLOCK) ch = PLAITS_RENDER_BLOCK;
                plaits_voice_render(r->eng, v_tmp + off, ch, k3);
                off += ch;
            }
        }

        /* 2. Per-track Filter + Analog Drive + Amp Envelope + Pan + Sends (sub-block coefs!) */
        int self_enveloped = mch_is_lxr(r->cur_mch) || (r->cur_mch == MCH_SAMPLE) ||
                             r->cur_mch == MCH_PL_BD || r->cur_mch == MCH_PL_SD ||
                             r->cur_mch == MCH_PL_HH || r->cur_mch == MCH_RINGY ||
                             r->cur_mch == MCH_DRYAD || r->cur_mch == MCH_TRYAD;
        float flt_env_amt = ((float)c->flt_env - 50.0f) * 0.015f;
        float q_damp = 1.95f - res01 * 1.75f;
        if (q_damp < 0.16f) q_damp = 0.16f;
        float pan_l = fl_clamp(1.0f - pan * 0.5f, 0.0f, 1.0f) * lvl01 * 0.55f;
        float pan_r = fl_clamp(1.0f + pan * 0.5f, 0.0f, 1.0f) * lvl01 * 0.55f;
        float drv_gain = 1.0f + drv01 * drv01 * 9.0f;
        float drv_inv_comp = 1.0f / (1.0f + drv01 * 0.65f);
        float crush_step = 1.0f + drv01 * drv01 * 18.0f;
        float crush_q = (c->drive_type == DRV_CRUSH && drv01 > 0.01f) ? fm_exp2f(15.0f - drv01 * 11.5f) : 32768.0f;
        float crush_inv_q = 1.0f / crush_q;
        float pk = 0.0f;

        /* Precompute filter coefficients per 16-sample sub-block (16x faster on AC7911B!) */
        int flt_bypass = (c->flt_type == FLT_LP24 && cut01 > 0.97f && res01 < 0.05f &&
                          flt_env_amt > -0.01f && flt_env_amt < 0.01f);
        float fg = 0.5f, fq_g = 1.5f, finv1 = 0.5f, f14_g = 1.914f, finv2 = 0.5f;
        int dj_hp = 0;

        for (i = 0; i < n; i++) {
            if (!flt_bypass && (i & 15u) == 0u) {
                float c_eff = fl_clamp(cut01 + flt_env_amt * r->env_amp, 0.02f, 0.99f);
                float hz = 32.0f * fm_exp2f(c_eff * 9.0f);
                if (hz > 17500.0f) hz = 17500.0f;
                fg = hz * (FM_PI / 44100.0f);
                if (fg > 0.92f) fg = 0.92f;
                fq_g = q_damp + fg;
                finv1 = 1.0f / (1.0f + fg * fq_g);
                f14_g = 1.414f + fg;
                finv2 = 1.0f / (1.0f + fg * f14_g);
                dj_hp = (c_eff >= 0.5f);
            }

            /* Update track envelope */
            if (r->in_atk) {
                r->env_amp += r->env_atk_rate;
                if (r->env_amp >= 1.0f) { r->env_amp = 1.0f; r->in_atk = 0; }
            } else {
                r->env_amp *= r->env_amp_mul;
            }
            float y = fl_finite(v_tmp[i]);
            if (!self_enveloped) {
                y *= r->env_amp * r->vel;
                if (!r->in_atk && r->env_amp < 0.0004f) r->sounding = 0;
            } else {
                if (r->in_atk) y *= r->env_amp;
                else if (r->env_amp < 0.0002f && !mch_is_lxr(r->cur_mch) && r->cur_mch != MCH_SAMPLE) {
                    if (y > -0.0005f && y < 0.0005f) r->sounding = 0;
                }
            }

            if (!flt_bypass) {
                float hp = (y - fq_g * r->s1_ic1 - r->s1_ic2) * finv1;
                float bp = fg * hp + r->s1_ic1;
                r->s1_ic1 = fg * hp + bp;
                float lp = fg * bp + r->s1_ic2;
                r->s1_ic2 = fg * bp + lp;
                if (c->flt_type == FLT_LP12) {
                    y = lp;
                } else if (c->flt_type == FLT_HP) {
                    y = hp;
                } else if (c->flt_type == FLT_BP) {
                    y = bp;
                } else if (c->flt_type == FLT_DJ) {
                    y = dj_hp ? hp : lp;
                } else {
                    float hp2 = (lp - f14_g * r->s2_ic1 - r->s2_ic2) * finv2;
                    float bp2 = fg * hp2 + r->s2_ic1;
                    r->s2_ic1 = fg * hp2 + bp2;
                    float lp2 = fg * bp2 + r->s2_ic2;
                    r->s2_ic2 = fg * bp2 + lp2;
                    y = lp2;
                }
            }

            /* Per-track analog drive */
            y = apply_track_drive(y, c->drive_type, drv01, drv_gain, drv_inv_comp,
                                  crush_step, crush_q, crush_inv_q, r);
            y = fl_finite(y);

            /* Pre-fader sidechain tap (works even if muted = ghost sidechain!) */
            if (is_sc) sc_mono[i] += y * lvl01;

            if (!c->muted) {
                float yl = y * pan_l;
                float yr = y * pan_r;
                dry_l[i] += yl;
                dry_r[i] += yr;
                if (sa01 > 0.005f) { send_a_l[i] += yl * sa01; send_a_r[i] += yr * sa01; }
                if (sb01 > 0.005f) { send_b_l[i] += yl * sb01; send_b_r[i] += yr * sb01; }
                float ay = fm_fabsf(y) * lvl01;
                if (ay > pk) pk = ay;
            }
            if (t == sel_trk && (i & 3u) == 0u) {
                uint32_t wi = i >> 2;
                if (wi < 64u) g_vviz.wave[wi] = fl_clamp(y, -1.0f, 1.0f);
            }
        }
        /* Protect filter integrator state against denormals / NaN latch */
        r->s1_ic1 = fl_finite(r->s1_ic1); r->s1_ic2 = fl_finite(r->s1_ic2);
        r->s2_ic1 = fl_finite(r->s2_ic1); r->s2_ic2 = fl_finite(r->s2_ic2);
        g_vviz.peak[t] = pk > g_vviz.peak[t] ? pk : g_vviz.peak[t] * 0.86f;
    }
    g_vviz.active_mask = active_mask;
}
