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
    uint8_t  flt_env, flt_dec, atk, hold;
    uint8_t  bark_level, bark_bias, bark_tone, bark_rm;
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
    /* Per-track AMP Envelope (AD/AHD/GATE) & dedicated Filter Envelope */
    float    env_amp;
    float    env_amp_mul;
    float    env_atk_rate;
    uint32_t env_hold_left;
    uint8_t  env_stage; /* 0=off, 1=atk, 2=hold/gate, 3=decay */
    float    env_flt;
    float    env_flt_mul;
    float    choke_gain;
    /* Per-track ZDF SVF (2 cascaded stages for LP24) */
    float    s1_ic1, s1_ic2;
    float    s2_ic1, s2_ic2;
    /* Per-track Crescent BARK state (28 bytes/track!) */
    float    bark_hp1, bark_hp2, bark_lp;
    float    crush_hold, crush_cnt;
    float    bark_sag, rm_ph;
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

/* Division-free C1 cubic soft clipper (~3 FPU cycles vs ~22 cycles for fdiv.s Padé tanh!) */
static inline float fl_tanh(float x)
{
    if (x >= 1.5f) return 1.0f;
    if (x <= -1.5f) return -1.0f;
    return x * (1.0f - (4.0f / 27.0f) * x * x);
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
    lk->flt_env   = c->flt_env;
    lk->flt_dec   = c->flt_dec;
    lk->atk       = c->atk;
    lk->hold      = c->hold;
    lk->bark_level= c->bark_level;
    lk->bark_bias = c->bark_bias;
    lk->bark_tone = c->bark_tone;
    lk->bark_rm   = c->bark_rm_mix;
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
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_FLT_ENV, &v))   lk->flt_env = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_FLT_DEC, &v))   lk->flt_dec = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_ATK, &v))       lk->atk = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_HOLD, &v))      lk->hold = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_BARK_LVL, &v))  lk->bark_level = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_BARK_BIAS, &v)) lk->bark_bias = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_BARK_TONE, &v)) lk->bark_tone = (uint8_t)v;
    if (plock_get(pat, (uint8_t)t, (uint8_t)step_idx, PL_BARK_RM, &v))   lk->bark_rm = (uint8_t)v;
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
                trk_rt[o].env_stage = 0u;
            }
        }
    }

    load_step_locks(&r->lk, pat, trk, step_idx);
    float n_st = note_st + (float)r->lk.tune;
    if (r->cur_mch == MCH_SAMPLE) {
        n_st += ((float)r->lk.k[0] - 50.0f) * 0.24f;
    }
    r->note_f = fl_clamp(n_st, 12.0f, 116.0f);
    g_vviz.note[trk] = r->note_f;
    g_vviz.trig_cnt[trk]++;
    r->vel = fl_clamp(vel01, 0.05f, 1.0f);
    r->gate = 1;
    r->sounding = 1;
    r->choke_gain = 1.0f;

    /* AMP Envelope (AD / AHD / GATE) */
    uint8_t atk_u = r->lk.atk;
    uint8_t hold_u = (c->env_mode == EMODE_AHD) ? r->lk.hold : 0u;
    float hold_s = (hold_u > 0u) ? (((float)hold_u * 0.01f) * ((float)hold_u * 0.01f) * 0.90f) : 0.0f;
    r->env_hold_left = (uint32_t)(hold_s * 44100.0f);
    if (atk_u <= 1u) {
        r->env_amp = 1.0f;
        r->env_atk_rate = 1.0f;
        r->env_stage = (r->env_hold_left > 0u || c->env_mode == EMODE_GATE) ? 2u : 3u;
    } else {
        float a01 = (float)atk_u * 0.01f;
        float atk_s = 0.002f + a01 * a01 * 1.40f;
        r->env_atk_rate = 1.0f / (atk_s * 44100.0f);
        r->env_stage = 1u;
        r->env_amp = 0.0f;
    }
    float dec01 = (float)r->lk.decay * 0.01f;
    float dec_s = 0.025f + dec01 * dec01 * 3.20f;
    r->env_amp_mul = 1.0f - (1.0f / (dec_s * 44100.0f));

    /* Dedicated Filter Envelope (stepped every 8 samples) */
    r->env_flt = 1.0f;
    {
        float fd01 = (float)r->lk.flt_dec * 0.01f;
        float fd_s = 0.015f + fd01 * fd01 * 2.20f;
        r->env_flt_mul = 1.0f - (8.0f / (fd_s * 44100.0f));
        if (r->env_flt_mul < 0.5f) r->env_flt_mul = 0.5f;
    }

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
        trk_rt[t].env_flt = 0.0f;
        trk_rt[t].env_stage = 0u;
        trk_rt[t].env_hold_left = 0u;
        trk_rt[t].s1_ic1 = trk_rt[t].s1_ic2 = 0.0f;
        trk_rt[t].s2_ic1 = trk_rt[t].s2_ic2 = 0.0f;
        trk_rt[t].bark_hp1 = trk_rt[t].bark_hp2 = trk_rt[t].bark_lp = 0.0f;
        trk_rt[t].bark_sag = 0.0f;
        g_vviz.peak[t] = 0.0f;
        g_vviz.env_amp[t] = 0.0f;
        g_vviz.env_flt[t] = 0.0f;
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

/* ---- Crescent BARK Per-Track Insert DSP (28 B/track state, 0% CPU when BYPASS) ---- */
static inline float bark_soft_clip(float x)
{
    float ax = fm_fabsf(x);
    if (ax < 2.5f) return x * (1.0f - ax * (0.32f - 0.032f * ax));
    return (x > 0.0f) ? 1.0f : ((x < 0.0f) ? -1.0f : 0.0f);
}

static inline float bark_tri_fold(float xf)
{
    float y = fm_fabsf(xf + 1.0f);
    y -= 4.0f * fm_floorf(y * 0.25f);
    return y <= 2.0f ? (y - 1.0f) : (3.0f - y);
}

static float bark_drive_gain(uint8_t mode, float k0)
{
    switch (mode) {
    case BARK_HARD:  return fm_exp2f(k0 * 6.5f);
    case BARK_FOLD:  return fm_exp2f(k0 * 5.2f);
    case BARK_TRI:   return fm_exp2f(k0 * 5.5f);
    case BARK_SHRED: return fm_exp2f(k0 * 5.8f);
    case BARK_DRYAD: return 1.0f + 3.0f * k0 + 5.2f * k0 * k0;
    default:         return fm_exp2f(k0 * 6.0f); /* BARK_SCURVE */
    }
}

static float bark_curve(uint8_t mode, float v)
{
    switch (mode) {
    case BARK_HARD:
        return fl_clamp(v, -1.0f, 1.0f);
    case BARK_FOLD: {
        float t = (v + 1.0f) * 0.25f;
        t -= fm_floorf(t);
        return 1.0f - 4.0f * fm_fabsf(t - 0.5f);
    }
    case BARK_TRI: {
        float av = fm_fabsf(v);
        if (av <= 1.0f) return v;
        if (av < 2.0f) return v > 0.0f ? (2.0f - av) : (av - 2.0f);
        return 0.0f;
    }
    case BARK_SHRED: {
        float av = fm_fabsf(v);
        if (av <= 0.65f) return v;
        {
            float w = v * 0.5f + 0.5f;
            float saw = 2.0f * (w - fm_floorf(w)) - 1.0f;
            float blend = fl_clamp((av - 0.65f) * 1.4f, 0.0f, 1.0f);
            return bark_soft_clip(v) * (1.0f - 0.85f * blend) + saw * (0.85f * blend);
        }
    }
    default: /* BARK_SCURVE */
        return bark_soft_clip(v);
    }
}

float fl_bark_shape(uint8_t mode, float x, float k0, float k2)
{
    if (mode == BARK_BYPASS) return fl_clamp(x, -1.0f, 1.0f);
    if (mode == BARK_DRYAD) {
        if (k0 < 0.005f && k2 < 0.005f) return x;
        float d = bark_drive_gain(BARK_DRYAD, k0);
        float bias = 0.34f * k0 + 0.14f * k2;
        float dc = bark_soft_clip(bias);
        float dr = x * d;
        float tri = bark_soft_clip(dr + bias) - dc;
        float fmix = fl_clamp(0.18f * k0 * k0 + 0.72f * k2, 0.0f, 0.85f);
        float fld = fmix > 0.005f ? bark_soft_clip(bark_tri_fold(dr * 0.55f) * 1.45f) : 0.0f;
        float norm = 1.0f - 0.28f * fm_fabsf(dc);
        return bark_soft_clip((tri * (1.0f - 0.52f * fmix) + fld * (0.78f * fmix)) * norm);
    }
    if (mode == BARK_CRUSH) {
        if (k2 < 0.01f) return fl_clamp(x, -1.0f, 1.0f);
        float bits = 16.0f * fm_exp2f(-k2 * 3.8f);
        float c_gain = 1.0f + k2 * 3.0f;
        float levels = fm_exp2f(bits - 1.0f);
        float xs = fl_clamp(x * c_gain, -1.0f, 1.0f);
        return fl_clamp(fm_floorf(xs * levels + 0.5f) / levels, -1.0f, 1.0f);
    }
    {
        float d = bark_drive_gain(mode, k0);
        if (k2 <= 0.005f) return bark_curve(mode, x * d);
        float b = 0.45f * k2;
        return fl_clamp(bark_curve(mode, x * d + b) - bark_curve(mode, b), -1.0f, 1.0f);
    }
}

int fl_bark_overdriven(uint8_t mode, float x, float k0, float k2)
{
    float ax = fm_fabsf(x);
    if (mode == BARK_BYPASS) return 0;
    if (mode == BARK_CRUSH) return k0 >= 0.02f || k2 >= 0.02f;
    {
        float d = bark_drive_gain(mode, k0);
        switch (mode) {
        case BARK_HARD:  return ax * d >= 0.98f;
        case BARK_FOLD:  return ax * d > 1.0f;
        case BARK_TRI:   return ax * d > 1.0f;
        case BARK_SHRED: return ax * d > 0.65f;
        case BARK_DRYAD: return (k0 >= 0.02f || k2 >= 0.02f) && (ax * d > 0.72f || k2 > 0.25f);
        default:         return ax * d > 1.15f;
        }
    }
}

static inline float bark_rm_sample(float x, float ph, float wave01)
{
    /* Morph SIN (parabolic fast sine) -> TRI -> SQR */
    float tri = 1.0f - 4.0f * fm_fabsf(ph - 0.5f);
    float s = tri * (1.2732f - 0.2732f * fm_fabsf(tri)); /* smooth sine approx, 0 trig calls */
    float sq = ph < 0.5f ? 1.0f : -1.0f;
    float car = (wave01 < 0.5f) ? (s + (tri - s) * (wave01 * 2.0f))
                                : (tri + (sq - tri) * ((wave01 - 0.5f) * 2.0f));
    return x * car;
}

static void bark_process_track(trk_rt_t *__restrict r, uint8_t mode, float k0, float lvl, float k2,
                               float tone, float rm_mix, float rm_freq01, float rm_wave,
                               int rm_post, float *__restrict buf, uint32_t n)
{
    uint32_t i;
    int has_rm = rm_mix > 0.005f;
    float rm_inc = has_rm ? (20.0f * fm_exp2f(rm_freq01 * 7.6438f) * (1.0f / 44100.0f)) : 0.0f;
    if (has_rm && !rm_post) {
        float ph = r->rm_ph;
        for (i = 0; i < n; i++) {
            float x = buf[i];
            buf[i] = x + (bark_rm_sample(x, ph, rm_wave) - x) * rm_mix;
            ph += rm_inc;
            if (ph >= 1.0f) ph -= fm_floorf(ph);
        }
        r->rm_ph = ph;
    }

    if (mode != BARK_BYPASS) {
        int do_hp = (tone > 0.55f);
        int do_lp = (tone < 0.45f);
        float tone_a = 0.0f;
        if (do_lp) {
            float hz = 420.0f * fm_exp2f((tone / 0.45f) * 5.4f);
            tone_a = fl_clamp(1.0f - fm_exp2f(-hz * (FM_TWO_PI * 1.442695f / 44100.0f)), 0.01f, 0.99f);
        } else if (do_hp) {
            float hz = 30.0f * fm_exp2f(((tone - 0.55f) / 0.45f) * 6.5f);
            tone_a = fl_clamp(1.0f - fm_exp2f(-hz * (FM_TWO_PI * 1.442695f / 44100.0f)), 0.002f, 0.92f);
        }
        float drive = bark_drive_gain(mode, k0);
        int has_asym = (mode != BARK_DRYAD && mode != BARK_CRUSH && k2 > 0.005f);
        float asym_b = 0.45f * k2;
        float asym_dc = has_asym ? bark_curve(mode, asym_b) : 0.0f;
        float d_bias = 0.34f * k0 + 0.14f * k2;
        float d_dc = bark_soft_clip(d_bias);
        float d_fmix = fl_clamp(0.18f * k0 * k0 + 0.72f * k2, 0.0f, 0.85f);
        float d_norm = 1.0f - 0.28f * fm_fabsf(d_dc);
        float d_wtri = (1.0f - 0.52f * d_fmix) * d_norm;
        float d_wfld = (0.78f * d_fmix) * d_norm;
        int d_has_fld = d_fmix > 0.005f;
        int dryad_clean = (k0 < 0.005f && k2 < 0.005f);
        float c_step = (mode == BARK_CRUSH && k0 >= 0.01f) ? fm_exp2f(-k0 * 8.2f) : 1.0f;
        float c_gain = 1.0f + k2 * 3.0f;
        float c_levels = (mode == BARK_CRUSH && k2 >= 0.01f) ? fm_exp2f(16.0f * fm_exp2f(-k2 * 3.8f) - 1.0f) : 0.0f;
        float c_inv_levels = c_levels > 0.0f ? (1.0f / c_levels) : 0.0f;

        float hp1 = r->bark_hp1, hp2 = r->bark_hp2, lp = r->bark_lp;
        float cph = r->crush_cnt, chold = r->crush_hold, sag = r->bark_sag;

        for (i = 0; i < n; i++) {
            float x = buf[i], wet;
            if (do_hp) {
                hp1 += tone_a * (x - hp1); x -= hp1;
                hp2 += tone_a * (x - hp2); x -= hp2;
            }
            if (mode == BARK_DRYAD) {
                if (dryad_clean) {
                    wet = x;
                } else {
                    float ax = fm_fabsf(x);
                    sag += (ax > sag ? 0.012f : 0.0005f) * (ax - sag);
                    float sc = sag > 1.2f ? 1.2f : (sag < 0.0f ? 0.0f : sag);
                    float dr = x * drive * (1.0f - 0.28f * sc);
                    float tri = bark_soft_clip(dr + d_bias) - d_dc;
                    float fld = d_has_fld ? bark_soft_clip(bark_tri_fold(dr * 0.55f) * 1.45f) : 0.0f;
                    wet = bark_soft_clip(tri * d_wtri + fld * d_wfld);
                }
            } else if (mode == BARK_CRUSH) {
                cph += c_step;
                if (cph >= 1.0f) {
                    cph -= 1.0f;
                    if (cph >= 1.0f) cph = 0.0f;
                    if (c_levels <= 0.0f) {
                        chold = fl_clamp(x, -1.0f, 1.0f);
                    } else {
                        float xs = fl_clamp(x * c_gain, -1.0f, 1.0f);
                        chold = fl_clamp(fm_floorf(xs * c_levels + 0.5f) * c_inv_levels, -1.0f, 1.0f);
                    }
                }
                wet = chold;
            } else if (has_asym) {
                wet = fl_clamp(bark_curve(mode, x * drive + asym_b) - asym_dc, -1.0f, 1.0f);
            } else {
                wet = bark_curve(mode, x * drive);
            }
            if (do_lp) {
                lp += tone_a * (wet - lp);
                wet = lp;
            }
            buf[i] = wet * lvl;
        }
        r->bark_hp1 = fl_finite(hp1); r->bark_hp2 = fl_finite(hp2); r->bark_lp = fl_finite(lp);
        r->crush_cnt = cph; r->crush_hold = fl_finite(chold); r->bark_sag = fl_finite(sag);
    }

    if (has_rm && rm_post) {
        float ph = r->rm_ph;
        for (i = 0; i < n; i++) {
            float x = buf[i];
            buf[i] = x + (bark_rm_sample(x, ph, rm_wave) - x) * rm_mix;
            ph += rm_inc;
            if (ph >= 1.0f) ph -= fm_floorf(ph);
        }
        r->rm_ph = ph;
    }
}

/* Estimated AC7911B Core CPU weight (%) per machine for dynamic Core 1 / Core 2 balancing */
static uint8_t mch_cpu_weight(uint8_t mch)
{
    switch (mch) {
    case MCH_TRYAD:    return 38u;
    case MCH_DRYAD:    return 34u;
    case MCH_RINGY:    return 24u;
    case MCH_SWARMZ:   return 18u;
    case MCH_RIFTIA:   return 16u;
    case MCH_PL_MODAL: return 16u;
    case MCH_RAINS:    return 10u;
    case MCH_SAMPLE:   return 3u;
    case MCH_LXR_DRUM:
    case MCH_LXR_SNARE:
    case MCH_LXR_FM:
    case MCH_LXR_CYM:  return 4u;
    default:           return 10u; /* curated Plaits */
    }
}

int voice_poll_rains_events(int trk, uint32_t *cursor, voice_rains_ev_t *out, int max_n)
{
    if (trk < 0 || trk >= N_TRACKS || !cursor || !out || max_n <= 0) return 0;
    const trk_rt_t *r = &trk_rt[trk];
    if (r->cur_mch != MCH_RAINS || !r->eng) return 0;
    const osc_rains_t *rn = (const osc_rains_t *)r->eng;
    uint32_t seq = rn->ev_seq;
    uint32_t cur = *cursor;
    if (seq == cur) return 0;
    if (seq - cur > (uint32_t)RAINS_EV_LEN) cur = seq - (uint32_t)RAINS_EV_LEN;
    int got = 0;
    while (cur != seq && got < max_n) {
        const rains_ev_t *e = &rn->ev_ring[cur & (RAINS_EV_LEN - 1u)];
        out[got].u      = e->u;
        out[got].tonal  = e->tonal;
        out[got].rel    = e->rel;
        out[got].lead_s = e->lead_s;
        got++;
        cur++;
    }
    *cursor = cur;
    return got;
}

uint8_t voice_plan_core2_mask(const pattern_t *pat, uint32_t c2_fx_pct)
{
    uint32_t w[N_TRACKS];
    uint32_t c1_load = 0u;
    uint32_t c2_load = c2_fx_pct < 12u ? 12u : (c2_fx_pct > 55u ? 55u : c2_fx_pct);
    uint8_t sc_src = pat->fx.mst_sc_src;
    uint8_t mask = 0u, am = 0u;
    int t, pass;

    for (t = 0; t < N_TRACKS; t++) {
        const trk_rt_t *r = &trk_rt[t];
        const track_cfg_t *c = &pat->trk[t];
        int is_sc = (sc_src == SC_T1 && t == 0) ||
                    (sc_src == SC_T2 && t == 1) ||
                    (sc_src == SC_T1_T2 && (t == 0 || t == 1));
        if (r->sounding) am |= (uint8_t)(1u << t);
        if (!r->sounding || !r->eng || (c->muted && !is_sc)) {
            w[t] = 0u;
        } else {
            w[t] = mch_cpu_weight(r->cur_mch);
            c1_load += w[t];
        }
    }
    g_vviz.active_mask = am;

    /* Greedily offload heaviest sounding tracks to Core 2 while doing so lowers max(Core 1, Core 2) */
    for (pass = 0; pass < 4; pass++) {
        int best = -1;
        uint32_t best_w = 0u;
        for (t = 0; t < N_TRACKS; t++) {
            if ((mask & (1u << t)) == 0u && w[t] > best_w) {
                best = t;
                best_w = w[t];
            }
        }
        if (best < 0) break;
        uint32_t cur_max = c1_load > c2_load ? c1_load : c2_load;
        uint32_t new_c1  = c1_load - best_w;
        uint32_t new_c2  = c2_load + best_w;
        uint32_t new_max = new_c1 > new_c2 ? new_c1 : new_c2;
        if (new_max + 2u < cur_max) {
            mask |= (uint8_t)(1u << best);
            c1_load = new_c1;
            c2_load = new_c2;
        } else {
            /* Try next lighter track in case the heaviest one overshoots Core 2 */
            w[best] = 0u;
        }
    }
    return mask;
}

/* Scratch buffer off stack for single-core fallback */
static float v_tmp_default[256];

void voice_render_mask(const pattern_t *pat, uint8_t trk_mask, int sel_trk, float *__restrict v_tmp,
                       float *__restrict dry_l, float *__restrict dry_r,
                       float *__restrict send_a_l, float *__restrict send_a_r,
                       float *__restrict send_b_l, float *__restrict send_b_r,
                       float *__restrict sc_mono, uint32_t n)
{
    uint32_t i;
    int t;
    if (n > 256u) n = 256u;

    for (i = 0; i < n; i++) {
        dry_l[i] = 0.0f; dry_r[i] = 0.0f;
        send_a_l[i] = 0.0f; send_a_r[i] = 0.0f;
        send_b_l[i] = 0.0f; send_b_r[i] = 0.0f;
        sc_mono[i] = 0.0f;
    }

    uint8_t sc_src = pat->fx.mst_sc_src;

    for (t = 0; t < N_TRACKS; t++) {
        if ((trk_mask & (1u << t)) == 0u) continue;
        trk_rt_t *r = &trk_rt[t];
        const track_cfg_t *c = &pat->trk[t];
        float lfo = (c->lfo_dest != LD_NONE) ? lfo_step_block(r, c, n) : 0.0f;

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

        if (c->lfo_dest != LD_NONE) {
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
        }

        /* 1. Render raw mono machine block (STRICT 24-sample chunking for 24-max engines!) */
        if (mch_is_lxr(r->cur_mch)) {
            lxr_voice_t *lv = (lxr_voice_t *)r->eng;
            lxr_voice_set_params(lv, k0, k1, k2, k3);
            lxr_voice_render(lv, v_tmp, n);
            if (!lv->active) r->sounding = 0;
        } else if (r->cur_mch == MCH_SAMPLE) {
            sample_voice_t *sv = (sample_voice_t *)r->eng;
            sample_voice_render(sv, v_tmp, n);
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
        } else {
            memset(v_tmp, 0, n * sizeof(float));
        }

        /* 2. Per-track AMP Envelope (AD / AHD / GATE with Attack, Hold, Decay, Curve) */
        int self_enveloped = mch_is_lxr(r->cur_mch) || (r->cur_mch == MCH_SAMPLE) ||
                             r->cur_mch == MCH_PL_BD || r->cur_mch == MCH_PL_SD ||
                             r->cur_mch == MCH_PL_HH;
        uint8_t emode = c->env_mode;
        float curve01 = (float)c->env_curve * 0.01f;
        /* Apply full AMP envelope to melodic/synth engines AND to drum/sample tracks whenever user shapes atk/decay/gate */
        int shape_amp = (!self_enveloped) || (r->env_stage == 1u) || (emode == EMODE_GATE) ||
                        ((lk->valid ? lk->decay : c->decay) < 96u) || (c->hold > 0u);
        {
            float ea = r->env_amp, emul = r->env_amp_mul, eatk = r->env_atk_rate, vel = r->vel;
            uint8_t stg = r->env_stage; /* 0=off, 1=atk, 2=hold/gate, 3=decay */
            uint32_t hleft = r->env_hold_left;
            if (shape_amp) {
                float vel_g = self_enveloped ? 1.0f : vel;
                int do_curve = (curve01 < 0.44f || curve01 > 0.56f);
                float c_mix = (curve01 - 0.5f) * 2.0f; /* -1 = snappy EXP, 0 = LIN, +1 = plush LOG */
                for (i = 0; i < n; i++) {
                    if (stg == 1u) {
                        ea += eatk;
                        if (ea >= 1.0f) {
                            ea = 1.0f;
                            stg = (hleft > 0u || emode == EMODE_GATE) ? 2u : 3u;
                        }
                    } else if (stg == 2u) {
                        if (emode == EMODE_GATE) {
                            if (!r->gate) stg = 3u;
                        } else if (hleft > 0u) {
                            hleft--;
                            if (hleft == 0u) stg = 3u;
                        } else {
                            stg = 3u;
                        }
                    } else if (stg == 3u) {
                        ea *= emul;
                    } else {
                        ea = 0.0f;
                    }
                    float g = ea;
                    if (do_curve) {
                        /* Fast division-free curve shaper: EXP (g*g) <-> LIN (g) <-> LOG (2g - g*g) */
                        float g2 = g * g;
                        g = (c_mix < 0.0f) ? (g + (-c_mix) * (g2 - g))
                                           : (g + c_mix * ((2.0f * g - g2) - g));
                    }
                    v_tmp[i] *= g * vel_g;
                }
                if (stg == 3u && ea < 0.0005f) {
                    ea = 0.0f;
                    stg = 0u;
                    r->sounding = 0;
                }
            }
            r->env_amp = ea;
            r->env_stage = stg;
            r->env_hold_left = hleft;
            g_vviz.env_amp[t] = ea;
        }

        /* Advance dedicated Filter Envelope (block-rate + live telemetry) */
        {
            float ef = r->env_flt;
            uint32_t j;
            for (j = 0u; j < n; j += 8u) ef *= r->env_flt_mul;
            if (ef < 0.0005f) ef = 0.0f;
            r->env_flt = ef;
            g_vviz.env_flt[t] = ef;
        }

        /* Resolve BARK parameters (pre/post filter routing support) */
        uint8_t bmode = c->bark_mode;
        float b_lvl  = (float)(lk->valid ? lk->bark_level : c->bark_level) * 0.01f;
        float b_bias = (float)(lk->valid ? lk->bark_bias  : c->bark_bias) * 0.01f;
        float b_tone = (float)(lk->valid ? lk->bark_tone  : c->bark_tone) * 0.01f;
        float b_rm   = (float)(lk->valid ? lk->bark_rm    : c->bark_rm_mix) * 0.01f;
        int bark_on  = (bmode != BARK_BYPASS) || (b_rm > 0.005f);
        int bark_pre = (c->bark_flags & 1u) != 0u;

        if (bark_on && bark_pre) {
            bark_process_track(r, bmode, drv01, b_lvl, b_bias, b_tone, b_rm,
                               (float)c->bark_rm_freq * 0.01f, (float)c->bark_rm_wave * 0.01f,
                               (c->bark_flags & 2u) != 0u, v_tmp, n);
        }

        /* 3. Per-track Filter (ZERO-COST BYPASS when wide open; dedicated Filter Env + Keytracking!) */
        float flt_env_amt = ((float)(lk->valid ? lk->flt_env : c->flt_env) - 50.0f) * 0.016f;
        float keytrk_off  = ((float)c->flt_keytrk * 0.01f) * ((r->note_f - 60.0f) * (1.0f / 48.0f));
        int has_fenv = (flt_env_amt > 0.01f || flt_env_amt < -0.01f);
        int flt_bypass = (c->flt_type == FLT_LP24 || c->flt_type == FLT_LP12) &&
                         cut01 > 0.96f && res01 < 0.05f && !has_fenv && c->flt_keytrk == 0u;
        if (!flt_bypass) {
            float q_damp = 1.95f - res01 * 1.75f;
            if (q_damp < 0.16f) q_damp = 0.16f;
            float c_eff = fl_clamp(cut01 + flt_env_amt * r->env_flt + keytrk_off, 0.02f, 0.99f);
            float hz = 32.0f * fm_exp2f(c_eff * 9.0f);
            if (hz > 17500.0f) hz = 17500.0f;
            float fg = hz * (FM_PI / 44100.0f);
            if (fg > 0.92f) fg = 0.92f;
            float fq_g = q_damp + fg;
            float finv1 = 1.0f / (1.0f + fg * fq_g);
            float f14_g = 1.414f + fg;
            float finv2 = 1.0f / (1.0f + fg * f14_g);
            float ic1 = r->s1_ic1, ic2 = r->s1_ic2;
            float ic3 = r->s2_ic1, ic4 = r->s2_ic2;
            uint8_t ft = c->flt_type;

            if (ft == FLT_LP24) {
                for (i = 0; i < n; i++) {
                    float hp = (v_tmp[i] - fq_g * ic1 - ic2) * finv1;
                    float bp = fg * hp + ic1; ic1 = fg * hp + bp;
                    float lp = fg * bp + ic2; ic2 = fg * bp + lp;
                    float hp2 = (lp - f14_g * ic3 - ic4) * finv2;
                    float bp2 = fg * hp2 + ic3; ic3 = fg * hp2 + bp2;
                    float lp2 = fg * bp2 + ic4; ic4 = fg * bp2 + lp2;
                    v_tmp[i] = lp2;
                }
            } else if (ft == FLT_LP12) {
                for (i = 0; i < n; i++) {
                    float hp = (v_tmp[i] - fq_g * ic1 - ic2) * finv1;
                    float bp = fg * hp + ic1; ic1 = fg * hp + bp;
                    float lp = fg * bp + ic2; ic2 = fg * bp + lp;
                    v_tmp[i] = lp;
                }
            } else if (ft == FLT_HP || (ft == FLT_DJ && c_eff >= 0.5f)) {
                for (i = 0; i < n; i++) {
                    float hp = (v_tmp[i] - fq_g * ic1 - ic2) * finv1;
                    float bp = fg * hp + ic1; ic1 = fg * hp + bp;
                    float lp = fg * bp + ic2; ic2 = fg * bp + lp;
                    v_tmp[i] = hp;
                }
            } else if (ft == FLT_BP) {
                for (i = 0; i < n; i++) {
                    float hp = (v_tmp[i] - fq_g * ic1 - ic2) * finv1;
                    float bp = fg * hp + ic1; ic1 = fg * hp + bp;
                    float lp = fg * bp + ic2; ic2 = fg * bp + lp;
                    v_tmp[i] = bp;
                }
            } else { /* FLT_DJ < 0.5 -> LP */
                for (i = 0; i < n; i++) {
                    float hp = (v_tmp[i] - fq_g * ic1 - ic2) * finv1;
                    float bp = fg * hp + ic1; ic1 = fg * hp + bp;
                    float lp = fg * bp + ic2; ic2 = fg * bp + lp;
                    v_tmp[i] = lp;
                }
            }
            r->s1_ic1 = fl_finite(ic1); r->s1_ic2 = fl_finite(ic2);
            r->s2_ic1 = fl_finite(ic3); r->s2_ic2 = fl_finite(ic4);
        }

        /* 4. Per-track Insert FX: Crescent BARK (Post-Filter default, 0% CPU when BYPASS!) */
        if (bark_on && !bark_pre) {
            bark_process_track(r, bmode, drv01, b_lvl, b_bias, b_tone, b_rm,
                               (float)c->bark_rm_freq * 0.01f, (float)c->bark_rm_wave * 0.01f,
                               (c->bark_flags & 2u) != 0u, v_tmp, n);
        }

        /* 5. Branch-hoisted Sidechain tap + Stereo Pan + Send A/B accumulation */
        if (is_sc) {
            for (i = 0; i < n; i++) sc_mono[i] += v_tmp[i] * lvl01;
        }
        float pk = 0.0f;
        if (!c->muted) {
            float pan_l = fl_clamp(1.0f - pan * 0.5f, 0.0f, 1.0f) * lvl01 * 0.55f;
            float pan_r = fl_clamp(1.0f + pan * 0.5f, 0.0f, 1.0f) * lvl01 * 0.55f;
            int do_sa = sa01 > 0.005f;
            int do_sb = sb01 > 0.005f;
            float sal = pan_l * sa01, sar = pan_r * sa01;
            float sbl = pan_l * sb01, sbr = pan_r * sb01;
            if (!do_sa && !do_sb) {
                for (i = 0; i < n; i++) {
                    float y = v_tmp[i];
                    dry_l[i] += y * pan_l;
                    dry_r[i] += y * pan_r;
                    float ay = fm_fabsf(y);
                    if (ay > pk) pk = ay;
                }
            } else {
                for (i = 0; i < n; i++) {
                    float y = v_tmp[i];
                    dry_l[i] += y * pan_l;
                    dry_r[i] += y * pan_r;
                    if (do_sa) { send_a_l[i] += y * sal; send_a_r[i] += y * sar; }
                    if (do_sb) { send_b_l[i] += y * sbl; send_b_r[i] += y * sbr; }
                    float ay = fm_fabsf(y);
                    if (ay > pk) pk = ay;
                }
            }
            pk *= lvl01;
        }
        if (t == sel_trk) {
            for (i = 0; i < 64u && (i << 2) < n; i++) {
                g_vviz.wave[i] = fl_clamp(v_tmp[i << 2], -1.0f, 1.0f);
            }
        }
        g_vviz.peak[t] = pk > g_vviz.peak[t] ? pk : g_vviz.peak[t] * 0.86f;
    }
}

void voice_render_block(const pattern_t *pat, int sel_trk,
                        float *dry_l, float *dry_r,
                        float *send_a_l, float *send_a_r,
                        float *send_b_l, float *send_b_r,
                        float *sc_mono, uint32_t n)
{
    uint8_t am = 0u;
    int t;
    voice_sync_kit(pat);
    voice_render_mask(pat, 0xFFu, sel_trk, v_tmp_default,
                      dry_l, dry_r, send_a_l, send_a_r, send_b_l, send_b_r, sc_mono, n);
    for (t = 0; t < N_TRACKS; t++) if (trk_rt[t].sounding) am |= (uint8_t)(1u << t);
    g_vviz.active_mask = am;
}
