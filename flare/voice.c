/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#include "voice.h"
#include "fx.h"
#include "plat.h"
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
#include "filter_multi.h"

sample_bank_t g_sbank;
voice_viz_t   g_vviz;

/* Shared 72 KB 16-byte-aligned engine arena across all 8 tracks */
#define TRACK_ARENA_BYTES (72u * 1024u)
static uint8_t track_arena[TRACK_ARENA_BYTES] __attribute__((aligned(16)));
/* Per-track 512-sample COMB delay lines for Crescent filter_multi_t (8 KiB total) */
static int16_t comb_mem[N_TRACKS][FILTER_COMB_LEN] __attribute__((aligned(32)));

typedef struct {
    uint32_t mask;       /* bit (1u << PL_*) set ONLY when that param is actually P-locked! */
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
    uint8_t  note_len;
    uint8_t  glide;
} trk_lock_state_t;

static float g_step_samples = 5334.677f; /* 16th-note duration at 124 BPM */
void voice_set_step_samples(float step_samps)
{
    if (step_samps >= 400.0f && step_samps <= 180000.0f) g_step_samples = step_samps;
}

typedef struct {
    void    *eng;
    uint32_t eng_bytes;
    uint8_t  cur_mch;
    uint8_t  cur_sub;
    uint8_t  gate;
    uint8_t  sounding;
    uint8_t  has_pitch;
    uint8_t  midi_held;
    uint8_t  midi_note;
    float    note_f;
    float    pitch_cur;
    float    pitch_target;
    float    vel;
    /* Per-track AMP Envelope (AD/AHD/GATE) & dedicated Filter Envelope */
    float    env_amp;
    float    env_amp_mul;
    float    env_atk_rate;
    uint32_t env_hold_left;
    uint32_t gate_samples_left; /* tempo-synced note length countdown (0xFFFFFFFFu = INF) */
    uint8_t  use_note_len;      /* 1 when step/track note_len != TRIG */
    uint8_t  env_stage; /* 0=off, 1=atk, 2=hold/gate, 3=decay */
    float    env_flt;
    float    env_flt_mul;
    float    choke_gain;
    /* Per-track Crescent 6-mode self-oscillating filter (lib/filter_multi.h) */
    filter_multi_t flt;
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
    /* Private per-track telemetry (written only by the core owning this track -> zero false sharing!) */
    float    viz_peak;
    float    viz_env_amp;
    float    viz_env_flt;
    float    viz_lfo_val;
    float    viz_lfo_ph;
    uint16_t cpu_q8;
    uint8_t  sel_wave_valid;
    uint8_t  blk24_pos;
    float    blk24[24];
    float    sel_wave[64];
} __attribute__((aligned(32))) trk_rt_t;

static trk_rt_t trk_rt[N_TRACKS] __attribute__((aligned(32)));
static uint32_t g_arena_used;

static inline __attribute__((always_inline)) float fl_clamp(float x, float lo, float hi)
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
    r->blk24_pos = 24u;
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
        trk_rt[t].has_pitch = 0;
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
        filter_multi_init(&trk_rt[t].flt, comb_mem[t]);
    }
}

int voice_sync_kit(const pattern_t *pat)
{
    int t, need_rebuild = 0, changed = 0;
    for (t = 0; t < N_TRACKS; t++) {
        uint8_t mch = pat->trk[t].machine;
        if (trk_rt[t].cur_mch != mch || !trk_rt[t].eng) {
            uint32_t need = mch_need_bytes(mch);
            if (trk_rt[t].eng && need <= trk_rt[t].eng_bytes) {
                /* Fast in-place single-track swap without disturbing the other 7 tracks! */
                trk_rt[t].sounding = 0;
                trk_rt[t].has_pitch = 0;
                trk_rt[t].env_amp = 0.0f;
                init_track_engine(t, mch, pat->trk[t].sub);
                g_vviz.trk_cpu_q8[t] = 0u;
                changed = 1;
            } else {
                need_rebuild = 1;
                break;
            }
        }
        if (trk_rt[t].cur_mch == MCH_RINGY && trk_rt[t].cur_sub != pat->trk[t].sub) {
            trk_rt[t].cur_sub = pat->trk[t].sub;
            rings_voice_set_model(trk_rt[t].eng, (int)(pat->trk[t].sub % N_RINGS_MODEL));
        }
    }
    if (need_rebuild) {
        rebuild_arena(pat);
        for (t = 0; t < N_TRACKS; t++) trk_rt[t].cpu_q8 = 0u;
        memset(g_vviz.trk_cpu_q8, 0, sizeof(g_vviz.trk_cpu_q8));
        return 1;
    }
    return changed;
}

#define LK_U8(lk, pl, def)  (((lk)->mask & (1u << (pl))) ? (lk)->def : c->def)
#define LK_S8(lk, pl, def)  (((lk)->mask & (1u << (pl))) ? (lk)->def : c->def)

static void load_step_locks(trk_lock_state_t *lk, const pattern_t *pat, int t, int step_idx)
{
    lk->mask = 0u;
    if (step_idx < 0 || t < 0 || t >= N_TRACKS) return;
    uint8_t st = (uint8_t)(step_idx & 127);
    /* O(1) instant exit for steps without P-locks (eliminates 24,576 iterations/track!) */
    if (!(pat->steps[t][st].flags & SF_PLOCK)) return;
    uint16_t k = pl_make_key((uint8_t)t, st);
    uint32_t i, lim = pat->lock_hi;
    if (lim > MAX_PLOCKS) lim = MAX_PLOCKS;
    for (i = 0; i < lim; i++) {
        if (pat->locks[i].key != k) continue;
        uint8_t p = pat->locks[i].param;
        int8_t  v = pat->locks[i].val;
        switch (p) {
        case PL_TUNE:      lk->tune = v;                lk->mask |= (1u << PL_TUNE); break;
        case PL_K1:        lk->k[0] = (uint8_t)v;       lk->mask |= (1u << PL_K1); break;
        case PL_K2:        lk->k[1] = (uint8_t)v;       lk->mask |= (1u << PL_K2); break;
        case PL_K3:        lk->k[2] = (uint8_t)v;       lk->mask |= (1u << PL_K3); break;
        case PL_K4:        lk->k[3] = (uint8_t)v;       lk->mask |= (1u << PL_K4); break;
        case PL_SUB:       lk->sub = (uint8_t)v;        lk->mask |= (1u << PL_SUB); break;
        case PL_CUTOFF:    lk->cutoff = (uint8_t)v;     lk->mask |= (1u << PL_CUTOFF); break;
        case PL_RESO:      lk->reso = (uint8_t)v;       lk->mask |= (1u << PL_RESO); break;
        case PL_DECAY:     lk->decay = (uint8_t)v;      lk->mask |= (1u << PL_DECAY); break;
        case PL_DRIVE:     lk->drive = (uint8_t)v;      lk->mask |= (1u << PL_DRIVE); break;
        case PL_LEVEL:     lk->level = (uint8_t)v;      lk->mask |= (1u << PL_LEVEL); break;
        case PL_PAN:       lk->pan = v;                 lk->mask |= (1u << PL_PAN); break;
        case PL_SEND_A:    lk->send_a = (uint8_t)v;     lk->mask |= (1u << PL_SEND_A); break;
        case PL_SEND_B:    lk->send_b = (uint8_t)v;     lk->mask |= (1u << PL_SEND_B); break;
        case PL_LFO_RATE:  lk->lfo_rate = (uint8_t)v;   lk->mask |= (1u << PL_LFO_RATE); break;
        case PL_LFO_DEPTH: lk->lfo_depth = v;           lk->mask |= (1u << PL_LFO_DEPTH); break;
        case PL_FLT_ENV:   lk->flt_env = (uint8_t)v;    lk->mask |= (1u << PL_FLT_ENV); break;
        case PL_FLT_DEC:   lk->flt_dec = (uint8_t)v;    lk->mask |= (1u << PL_FLT_DEC); break;
        case PL_ATK:       lk->atk = (uint8_t)v;        lk->mask |= (1u << PL_ATK); break;
        case PL_HOLD:      lk->hold = (uint8_t)v;       lk->mask |= (1u << PL_HOLD); break;
        case PL_BARK_LVL:  lk->bark_level = (uint8_t)v; lk->mask |= (1u << PL_BARK_LVL); break;
        case PL_BARK_BIAS: lk->bark_bias = (uint8_t)v;  lk->mask |= (1u << PL_BARK_BIAS); break;
        case PL_BARK_TONE: lk->bark_tone = (uint8_t)v;  lk->mask |= (1u << PL_BARK_TONE); break;
        case PL_BARK_RM:   lk->bark_rm = (uint8_t)v;    lk->mask |= (1u << PL_BARK_RM); break;
        case PL_NOTE_LEN:  lk->note_len = (uint8_t)v;   lk->mask |= (1u << PL_NOTE_LEN); break;
        case PL_GLIDE:     lk->glide = (uint8_t)v;      lk->mask |= (1u << PL_GLIDE); break;
        default: break;
        }
    }
}

static inline float env_decay_mul_from_u8(float dec01)
{
    /* Musical decay-to-silence time (0.025 s .. 6.5 s, 12 s at 100%) so drums stay snappy while
     * Ringy / Dryads / Tryads / Swarmz / Riftia / Rains bloom and resonate naturally like Crescent! */
    float dec_s = (dec01 >= 0.99f) ? 12.0f : (0.025f + dec01 * dec01 * 6.50f);
    float tau_samp = (dec_s * (1.0f / 4.5f)) * 44100.0f;
    if (tau_samp < 64.0f) tau_samp = 64.0f;
    return 1.0f - (1.0f / tau_samp);
}

void voice_trigger(int trk, const pattern_t *pat, float note_st, float vel01, int step_idx)
{
    if (trk < 0 || trk >= N_TRACKS) return;
    trk_rt_t *r = &trk_rt[trk];
    if (!r->eng) {
        (void)voice_sync_kit(pat);
        if (!r->eng) return;
    }
    const track_cfg_t *c = &pat->trk[trk];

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
    const trk_lock_state_t *lk = &r->lk;
    int8_t  eff_tune = LK_S8(lk, PL_TUNE, tune);
    uint8_t eff_k0   = LK_U8(lk, PL_K1, k[0]);
    uint8_t eff_k1   = LK_U8(lk, PL_K2, k[1]);
    uint8_t eff_k2   = LK_U8(lk, PL_K3, k[2]);
    uint8_t eff_k3   = LK_U8(lk, PL_K4, k[3]);
    uint8_t eff_sub  = LK_U8(lk, PL_SUB, sub);
    uint8_t eff_atk  = LK_U8(lk, PL_ATK, atk);
    uint8_t eff_hold = LK_U8(lk, PL_HOLD, hold);
    uint8_t eff_dec  = LK_U8(lk, PL_DECAY, decay);
    uint8_t eff_fdec = LK_U8(lk, PL_FLT_DEC, flt_dec);
    uint8_t eff_nlen = LK_U8(lk, PL_NOTE_LEN, note_len);
    uint8_t eff_gld  = LK_U8(lk, PL_GLIDE, glide);
    if (eff_nlen >= N_NLEN) eff_nlen = NLEN_TRIG;

    float n_st = note_st + (float)eff_tune;
    if (r->cur_mch == MCH_SAMPLE) {
        n_st += ((float)eff_k0 - 50.0f) * 0.24f;
    }
    float target_note = fl_clamp(n_st, 12.0f, 116.0f);
    int was_overlap = r->sounding && (
        (r->use_note_len && r->gate && r->gate_samples_left > 0u) ||
        (!r->use_note_len && r->env_stage == 2u) ||
        (r->midi_held > 0u)
    );
    int legato_glide = (eff_gld > 0u) && was_overlap && r->has_pitch;

    r->pitch_target = target_note;
    if (eff_gld == 0u || !r->has_pitch) {
        r->pitch_cur = target_note;
    }
    r->has_pitch = 1u;
    r->note_f = r->pitch_cur;
    g_vviz.note[trk] = r->note_f;
    fx_note_seed(target_note);
    r->vel = fl_clamp(vel01, 0.05f, 1.0f);
    r->gate = 1;
    r->sounding = 1;
    r->choke_gain = 1.0f;

    /* Per-step / per-track Note Length (TRIG = one-shot drum, 1/8..64 = tempo-synced steps, INF = latched) */
    if (eff_nlen == N_NLEN - 1u) {
        r->use_note_len = 1u;
        r->gate_samples_left = 0xFFFFFFFFu;
    } else if (eff_nlen > 0u) {
        float div_mul = (c->clk_div == DIV_1_4) ? 4.0f : (c->clk_div == DIV_1_2 ? 2.0f : (c->clk_div == DIV_2_1 ? 0.5f : 1.0f));
        uint32_t gs = (uint32_t)(NLEN_STEPS[eff_nlen] * g_step_samples * div_mul);
        if (gs < 64u) gs = 64u;
        r->use_note_len = 1u;
        r->gate_samples_left = gs;
    } else {
        r->use_note_len = 0u;
        r->gate_samples_left = 0u;
    }

    uint8_t hold_u = (c->env_mode == EMODE_AHD) ? eff_hold : 0u;
    float hold_s = (hold_u > 0u) ? (((float)hold_u * 0.01f) * ((float)hold_u * 0.01f) * 0.90f) : 0.0f;
    r->env_hold_left = (uint32_t)(hold_s * 44100.0f);
    float dec01 = (float)eff_dec * 0.01f;
    r->env_amp_mul = env_decay_mul_from_u8(dec01);

    float k0 = (float)eff_k0 * 0.01f;
    float k1 = (float)eff_k1 * 0.01f;
    float k2 = (float)eff_k2 * 0.01f;
    float k3 = (float)eff_k3 * 0.01f;
    float sub01 = fl_clamp((float)eff_sub * 0.01f, 0.0f, 1.0f);

    if (legato_glide) {
        /* True legato glide: keep AMP/FLT envelopes, LFO, blk24 ring, and oscillator phase running without re-attack! */
        g_vviz.legato_cnt[trk]++;
        if (r->env_stage == 3u && (r->use_note_len || r->env_hold_left > 0u || c->env_mode == EMODE_GATE)) {
            r->env_stage = 2u;
        } else if (r->env_stage == 2u && !r->use_note_len && r->env_hold_left == 0u && c->env_mode != EMODE_GATE && r->midi_held == 0u) {
            r->env_stage = 3u;
        }
        if (mch_is_lxr(r->cur_mch)) {
            lxr_voice_set_params((lxr_voice_t *)r->eng, k0, k1, k2, k3);
        } else if (r->cur_mch == MCH_RIFTIA) {
            osc_riftia_set_params((osc_riftia_t *)r->eng, k0, k1, k2, k3, 0.0f, sub01);
        } else if (r->cur_mch == MCH_SWARMZ) {
            osc_swarmz_set_params((osc_swarmz_t *)r->eng, k0, k1, k2, k3, 0.5f, sub01);
        } else if (r->cur_mch == MCH_RAINS) {
            osc_rains_set_params((osc_rains_t *)r->eng, k0, k1, k2, k3, 0.78f, sub01);
        } else if (r->cur_mch == MCH_DRYAD) {
            dryad_set_params((dryad_t *)r->eng, k0, k1, k2, k3, 0.25f, sub01);
        } else if (r->cur_mch == MCH_TRYAD) {
            tryad_set_params((tryad_t *)r->eng, k0, k1, k2, k3, 0.25f, sub01);
        } else if (r->cur_mch == MCH_RINGY) {
            rings_voice_set_params(r->eng, k0, k1, k2, k3);
        } else if (mch_is_plaits(r->cur_mch)) {
            plaits_voice_set_params(r->eng, k0, k1, k2);
        }
        return;
    }

    g_vviz.trig_cnt[trk]++;
    r->blk24_pos = 24u;

    /* AMP Envelope (AD / AHD / GATE, overridden by note_len when != TRIG) */
    if (eff_atk <= 1u) {
        r->env_amp = 1.0f;
        r->env_atk_rate = 1.0f;
        r->env_stage = (r->use_note_len || r->env_hold_left > 0u || c->env_mode == EMODE_GATE) ? 2u : 3u;
    } else {
        float a01 = (float)eff_atk * 0.01f;
        float atk_s = 0.002f + a01 * a01 * 1.40f;
        r->env_atk_rate = 1.0f / (atk_s * 44100.0f);
        r->env_stage = 1u;
        r->env_amp = 0.0f;
    }

    /* Dedicated Filter Envelope (stepped every 8 samples) */
    r->env_flt = 1.0f;
    {
        float fd01 = (float)eff_fdec * 0.01f;
        float fd_s = 0.015f + fd01 * fd01 * 2.00f;
        float tau8 = (fd_s * (1.0f / 4.0f)) * (44100.0f / 8.0f);
        if (tau8 < 2.0f) tau8 = 2.0f;
        r->env_flt_mul = 1.0f - (1.0f / tau8);
    }

    if (c->lfo_mode == LMODE_TRIG || c->lfo_mode == LMODE_ONE) {
        r->lfo_ph = (float)c->lfo_phase * 0.01f;
        if (r->lfo_ph >= 1.0f) r->lfo_ph -= 1.0f;
    } else if (c->lfo_mode == LMODE_HOLD) {
        r->lfo_sh = r->lfo_val;
    }

    if (mch_is_lxr(r->cur_mch)) {
        lxr_voice_t *lv = (lxr_voice_t *)r->eng;
        lxr_voice_set_params(lv, k0, k1, k2, k3);
        lxr_voice_trigger(lv, r->note_f, dec01, r->vel);
    } else if (r->cur_mch == MCH_SAMPLE) {
        sample_voice_trigger((sample_voice_t *)r->eng, &g_sbank, eff_sub, r->note_f, k1, k2, k3, r->vel);
    } else if (r->cur_mch == MCH_RIFTIA) {
        osc_riftia_set_params((osc_riftia_t *)r->eng, k0, k1, k2, k3, 0.0f, sub01);
        osc_riftia_note_on((osc_riftia_t *)r->eng, r->note_f);
    } else if (r->cur_mch == MCH_SWARMZ) {
        osc_swarmz_set_params((osc_swarmz_t *)r->eng, k0, k1, k2, k3, 0.5f, sub01);
        osc_swarmz_note_on((osc_swarmz_t *)r->eng, r->note_f);
    } else if (r->cur_mch == MCH_RAINS) {
        osc_rains_set_params((osc_rains_t *)r->eng, k0, k1, k2, k3, 0.78f, sub01);
        osc_rains_trigger((osc_rains_t *)r->eng, r->note_f);
    } else if (r->cur_mch == MCH_DRYAD) {
        dryad_set_params((dryad_t *)r->eng, k0, k1, k2, k3, 0.25f, sub01);
        dryad_trigger((dryad_t *)r->eng, r->note_f, r->vel);
    } else if (r->cur_mch == MCH_TRYAD) {
        tryad_set_params((tryad_t *)r->eng, k0, k1, k2, k3, 0.25f, sub01);
        tryad_trigger((tryad_t *)r->eng, r->note_f, r->vel);
    } else if (r->cur_mch == MCH_RINGY) {
        rings_voice_set_params(r->eng, k0, k1, k2, k3);
        rings_voice_note_on(r->eng, r->note_f, r->vel);
    } else if (mch_is_plaits(r->cur_mch)) {
        plaits_voice_set_params(r->eng, k0, k1, k2);
        plaits_voice_note_on(r->eng, r->note_f);
    }
}

void voice_midi_note_on(int trk, const pattern_t *pat, uint8_t midi_note, float vel01)
{
    if (trk < 0 || trk >= N_TRACKS) return;
    trk_rt_t *r = &trk_rt[trk];
    voice_trigger(trk, pat, (float)midi_note, vel01, -1);
    if (r->midi_held < 16u) r->midi_held++;
    r->midi_note = midi_note;
}

void voice_midi_note_off(int trk, uint8_t midi_note)
{
    if (trk < 0 || trk >= N_TRACKS) return;
    trk_rt_t *r = &trk_rt[trk];
    (void)midi_note;
    if (r->midi_held > 0u) r->midi_held--;
    if (r->midi_held == 0u) voice_note_off(trk);
}

void voice_note_off(int trk)
{
    if (trk < 0 || trk >= N_TRACKS) return;
    trk_rt[trk].gate = 0;
    trk_rt[trk].midi_held = 0u;
    trk_rt[trk].gate_samples_left = 0u;
    if (mch_is_plaits(trk_rt[trk].cur_mch) && trk_rt[trk].eng)
        plaits_voice_note_off(trk_rt[trk].eng);
}

void voice_panic(void)
{
    int t;
    for (t = 0; t < N_TRACKS; t++) {
        trk_rt[t].sounding = 0;
        trk_rt[t].gate = 0;
        trk_rt[t].midi_held = 0u;
        trk_rt[t].has_pitch = 0;
        trk_rt[t].env_amp = 0.0f;
        trk_rt[t].env_flt = 0.0f;
        trk_rt[t].env_stage = 0u;
        trk_rt[t].env_hold_left = 0u;
        trk_rt[t].gate_samples_left = 0u;
        trk_rt[t].use_note_len = 0u;
        filter_multi_reset(&trk_rt[t].flt);
        trk_rt[t].bark_hp1 = trk_rt[t].bark_hp2 = trk_rt[t].bark_lp = 0.0f;
        trk_rt[t].bark_sag = 0.0f;
        trk_rt[t].viz_peak = 0.0f;
        trk_rt[t].viz_env_amp = 0.0f;
        trk_rt[t].viz_env_flt = 0.0f;
        trk_rt[t].viz_lfo_val = 0.0f;
        trk_rt[t].sel_wave_valid = 0u;
        g_vviz.peak[t] = 0.0f;
        g_vviz.env_amp[t] = 0.0f;
        g_vviz.env_flt[t] = 0.0f;
        g_vviz.lfo_val[t] = 0.0f;
    }
    g_vviz.active_mask = 0u;
}

/* Tempo-synced LFO cycles per beat (4B, 2B, 1B, 1/2, 1/4, 1/8, 1/16, 1/32) */
static const float LFO_SYNC_CYC_PER_BEAT[8] = {
    0.0625f, 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f
};

static float lfo_step_block(trk_rt_t *r, const track_cfg_t *c, uint16_t tempo_bpm, uint32_t n)
{
    uint8_t rate_u = (r->lk.mask & (1u << PL_LFO_RATE)) ? r->lk.lfo_rate : c->lfo_rate;
    float hz;
    if (c->lfo_sync) {
        int di = ((int)rate_u * 7 + 50) / 100;
        if (di < 0) di = 0; else if (di > 7) di = 7;
        float bpm = (tempo_bpm >= 40u && tempo_bpm <= 240u) ? (float)tempo_bpm : 120.0f;
        hz = (bpm * (1.0f / 60.0f)) * LFO_SYNC_CYC_PER_BEAT[di];
    } else {
        float rate01 = (float)rate_u * 0.01f;
        hz = 0.08f * fm_exp2f(rate01 * 8.0f); /* 0.08 Hz .. 20.5 Hz */
    }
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
    float p = r->lfo_ph;
    if (c->lfo_mode == LMODE_FREE && c->lfo_phase > 0u) {
        p += (float)c->lfo_phase * 0.01f;
        if (p >= 1.0f) p -= 1.0f;
    }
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
    int8_t d_i = (r->lk.mask & (1u << PL_LFO_DEPTH)) ? r->lk.lfo_depth : c->lfo_depth;
    float out = v * ((float)d_i * 0.01f);
    r->viz_lfo_ph  = p;
    r->viz_lfo_val = out;
    return out;
}

static inline __attribute__((always_inline)) float fl_finite(float x)
{
    if (!(x == x) || x > 8.0f || x < -8.0f) return 0.0f;
    return x;
}

/* ---- Crescent BARK Per-Track Insert DSP (28 B/track state, 0% CPU when BYPASS) ---- */
static inline __attribute__((always_inline)) float bark_soft_clip(float x)
{
    float ax = fm_fabsf(x);
    if (ax < 2.5f) return x * (1.0f - ax * (0.32f - 0.032f * ax));
    return (x > 0.0f) ? 1.0f : ((x < 0.0f) ? -1.0f : 0.0f);
}

static inline __attribute__((always_inline)) float bark_tri_fold(float xf)
{
    float y = fm_fabsf(xf + 1.0f);
    y -= 4.0f * fm_floorf(y * 0.25f);
    return y <= 2.0f ? (y - 1.0f) : (3.0f - y);
}

static inline __attribute__((always_inline)) float bark_drive_gain(uint8_t mode, float k0)
{
    switch (mode) {
    case BARK_HARD:  return fm_exp2f(k0 * 6.5f);
    case BARK_FOLD:  return fm_exp2f(k0 * 5.2f);
    case BARK_FUZZ:  return 1.0f + 4.5f * k0;
    case BARK_TRI:   return fm_exp2f(k0 * 5.5f);
    case BARK_TUBE:  return 1.0f + 2.8f * k0 + 2.8f * k0 * k0;
    case BARK_SHRED: return fm_exp2f(k0 * 5.8f);
    case BARK_DRYAD: return 1.0f + 3.0f * k0 + 5.2f * k0 * k0;
    default:         return fm_exp2f(k0 * 6.0f); /* BARK_SCURVE */
    }
}

static inline __attribute__((always_inline)) float bark_curve(uint8_t mode, float v)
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

/* Exact Crescent 2-stage asymmetric filter drive circuits (FDRV_TUBE / FDRV_FUZZ) */
typedef struct {
    float g1, a1, dc1, h1;
    float g2, a2, dc2, norm;
    int   clean;
} bark_fdrv_t;

static inline __attribute__((always_inline)) void bark_fdrv_setup(uint8_t mode, float k0, float k2, bark_fdrv_t *c)
{
    c->clean = (k0 < 0.005f && k2 < 0.005f);
    if (mode == BARK_TUBE) {
        float d2 = k0 * k0;
        c->g1 = 1.0f + 2.8f * k0 + 2.8f * d2;
        c->a1 = 0.28f * k0 + 0.26f * k2;
        c->dc1 = bark_soft_clip(c->a1);
        c->h1 = 1.0f + 0.60f * k0;
        c->g2 = 1.0f + 1.4f * k0 + 1.0f * d2;
        c->a2 = 0.20f * k0 + 0.14f * k2;
        c->dc2 = bark_soft_clip(c->a2);
        c->norm = 1.0f / (1.0f + 0.22f * k0 + 0.30f * fm_fabsf(c->dc2));
    } else { /* BARK_FUZZ */
        c->g1 = 1.0f + 4.5f * k0;
        c->a1 = 0.16f * k0 + 0.12f * k2;
        c->dc1 = bark_soft_clip(c->a1);
        c->h1 = 0.58f;
        c->g2 = (k0 > 0.005f) ? fm_exp2f(k0 * 4.5f) : 1.0f;
        c->a2 = 0.28f * k0 + 0.34f * k2;
        c->dc2 = bark_soft_clip(c->a2);
        c->norm = (1.0f + 0.35f * k0) / (1.0f + fm_fabsf(c->dc2));
    }
}

static inline __attribute__((always_inline)) float bark_fdrv_apply(float x, const bark_fdrv_t *c)
{
    float s1 = (bark_soft_clip(x * c->g1 + c->a1) - c->dc1) * c->h1;
    return fl_clamp((bark_soft_clip(s1 * c->g2 + c->a2) - c->dc2) * c->norm, -1.0f, 1.0f);
}

float fl_bark_shape(uint8_t mode, float x, float k0, float k2)
{
    if (mode == BARK_BYPASS || mode >= N_BARK) return fl_clamp(x, -1.0f, 1.0f);
    if (mode == BARK_TUBE || mode == BARK_FUZZ) {
        bark_fdrv_t c;
        bark_fdrv_setup(mode, k0, k2, &c);
        return c.clean ? fl_clamp(x, -1.0f, 1.0f) : bark_fdrv_apply(x, &c);
    }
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
    if (mode == BARK_BYPASS || mode >= N_BARK) return 0;
    if (mode == BARK_CRUSH) return k0 >= 0.02f || k2 >= 0.02f;
    {
        float d = bark_drive_gain(mode, k0);
        switch (mode) {
        case BARK_HARD:  return ax * d >= 0.98f;
        case BARK_FOLD:  return ax * d > 1.0f;
        case BARK_FUZZ:  return (k0 >= 0.02f || k2 >= 0.02f) && (ax * d > 0.45f);
        case BARK_TRI:   return ax * d > 1.0f;
        case BARK_TUBE:  return (k0 >= 0.02f || k2 >= 0.02f) && (ax * d > 0.85f);
        case BARK_SHRED: return ax * d > 0.65f;
        case BARK_DRYAD: return (k0 >= 0.02f || k2 >= 0.02f) && (ax * d > 0.72f || k2 > 0.25f);
        default:         return ax * d > 1.15f;
        }
    }
}

static inline __attribute__((always_inline)) float bark_rm_sample(float x, float ph, float wave01)
{
    /* Morph SIN (parabolic fast sine) -> TRI -> SQR */
    float tri = 1.0f - 4.0f * fm_fabsf(ph - 0.5f);
    float s = tri * (1.2732f - 0.2732f * fm_fabsf(tri)); /* smooth sine approx, 0 trig calls */
    float sq = ph < 0.5f ? 1.0f : -1.0f;
    float car = (wave01 < 0.5f) ? (s + (tri - s) * (wave01 * 2.0f))
                                : (tri + (sq - tri) * ((wave01 - 0.5f) * 2.0f));
    return x * car;
}

static PLAT_RAM_CODE __attribute__((noinline)) void bark_process_track(trk_rt_t *__restrict r, uint8_t mode, float k0, float lvl, float k2,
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

    if (mode != BARK_BYPASS && mode < N_BARK) {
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
        int is_fdrv = (mode == BARK_TUBE || mode == BARK_FUZZ);
        bark_fdrv_t fd;
        if (is_fdrv) bark_fdrv_setup(mode, k0, k2, &fd);
        int has_asym = (!is_fdrv && mode != BARK_DRYAD && mode != BARK_CRUSH && k2 > 0.005f);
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
            if (is_fdrv) {
                wet = fd.clean ? x : bark_fdrv_apply(x, &fd);
            } else if (mode == BARK_DRYAD) {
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

static uint8_t flt_type_to_multi(uint8_t ft)
{
    static const uint8_t MAP[N_FLT] = {
        FILTER_BP12, FILTER_COMB, FILTER_HP12, FILTER_LP12, FILTER_LP24, FILTER_NOTCH
    };
    return ft < N_FLT ? MAP[ft] : FILTER_LP24;
}

/* Verbatim Crescent lib/filter_multi.h inner loop in zero-wait-state SRAM (.app_ram) */
static PLAT_RAM_CODE __attribute__((noinline, flatten)) void flt_multi_ram(
    filter_multi_t *__restrict f, float *__restrict buf, uint32_t n)
{
    filter_multi_process_block(f, buf, n);
}

static uint32_t fx_algo_floor_pct(uint8_t fx1_algo)
{
    switch (fx1_algo) {
    case FXA_TRYAD:     return 44u;
    case FXA_CLOUDY:    return 40u;
    case FXA_SAP:       return 36u;
    case FXA_BEADY:     return 34u;
    default:            return 28u; /* TAPE_DLY / PING_PONG + Clouds Reverb + Master */
    }
}

uint8_t voice_plan_core2_mask(const pattern_t *pat, uint32_t c2_fx_pct)
{
    uint32_t w[N_TRACKS];
    int active_idx[N_TRACKS];
    int n_act = 0;
    uint32_t total_v = 0u;
    uint32_t floor_pct = fx_algo_floor_pct(pat->fx.fx1_algo);
    uint32_t c2_base = (c2_fx_pct < floor_pct) ? floor_pct : c2_fx_pct;
    uint8_t sc_src = pat->fx.mst_sc_src;
    uint8_t am = 0u;
    int t;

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
            uint32_t meas = (uint32_t)(r->cpu_q8 >> 8);
            w[t] = meas > 0u ? meas : (uint32_t)mch_cpu_weight(r->cur_mch);
            total_v += w[t];
            active_idx[n_act++] = t;
        }
    }
    g_vviz.active_mask = am;

    /* If Core 2 FX is already heavier than all voices combined, keep all voices on Core 1 */
    if (n_act == 0 || c2_base >= total_v) return 0u;

    /* Exact optimal 2-core partition over the n_act <= 8 sounding tracks (<= 256 subsets, < 2 us!) */
    uint32_t best_max = (total_v > c2_base) ? total_v : c2_base;
    uint8_t  best_mask = 0u;
    uint32_t sub, lim = 1u << (uint32_t)n_act;
    for (sub = 1u; sub < lim; sub++) {
        uint32_t c2_add = 0u;
        int k;
        for (k = 0; k < n_act; k++) {
            if (sub & (1u << (uint32_t)k)) c2_add += w[active_idx[k]];
        }
        uint32_t c1 = total_v - c2_add;
        uint32_t c2 = c2_base + c2_add;
        uint32_t mx = c1 > c2 ? c1 : c2;
        if (mx < best_max) {
            best_max = mx;
            uint8_t m = 0u;
            for (k = 0; k < n_act; k++)
                if (sub & (1u << (uint32_t)k)) m |= (uint8_t)(1u << active_idx[k]);
            best_mask = m;
        }
    }
    return best_mask;
}

/* Scratch buffer off stack for single-core fallback */
static float v_tmp_default[256];

void voice_render_mask(const pattern_t *pat, uint16_t tempo_bpm, uint8_t trk_mask, int sel_trk, float *__restrict v_tmp,
                       float *__restrict dry_l, float *__restrict dry_r,
                       float *__restrict send_a_l, float *__restrict send_a_r,
                       float *__restrict send_b_l, float *__restrict send_b_r,
                       float *__restrict sc_mono, uint32_t n)
{
    uint32_t i;
    int t;
    if (n > 256u) n = 256u;
    float inv_budget_q8 = 25600.0f / ((float)n * (float)PLAT_TICKS_PER_US * (1000000.0f / 44100.0f));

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
        /* Always step LFO when destination is active OR track is selected (so UI playhead moves live!) */
        float lfo = (c->lfo_dest != LD_NONE || t == sel_trk) ? lfo_step_block(r, c, tempo_bpm, n) : 0.0f;
        if (c->lfo_dest == LD_NONE) lfo = 0.0f;

        /* Always allow sidechain tap on T1/T2 even when track is muted (ghost sidechain!) */
        int is_sc = (sc_src == SC_T1 && t == 0) ||
                    (sc_src == SC_T2 && t == 1) ||
                    (sc_src == SC_T1_T2 && (t == 0 || t == 1));
        if (!r->sounding || !r->eng || (c->muted && !is_sc)) {
            r->viz_peak *= 0.84f;
            if (t == sel_trk) {
                for (i = 0; i < 64u; i++) r->sel_wave[i] *= 0.8f;
                r->sel_wave_valid = 1u;
            }
            continue;
        }

        uint32_t tt0 = plat_ticks24();

        /* Resolve effective parameters (live track cfg overridden ONLY by active step P-locks + LFO!) */
        const trk_lock_state_t *lk = &r->lk;
        float k0    = (float)LK_U8(lk, PL_K1, k[0]) * 0.01f;
        float k1    = (float)LK_U8(lk, PL_K2, k[1]) * 0.01f;
        float k2    = (float)LK_U8(lk, PL_K3, k[2]) * 0.01f;
        float k3    = (float)LK_U8(lk, PL_K4, k[3]) * 0.01f;
        float cut01 = (float)LK_U8(lk, PL_CUTOFF, cutoff) * 0.01f;
        float res01 = (float)LK_U8(lk, PL_RESO, reso) * 0.01f;
        float dec01 = (float)LK_U8(lk, PL_DECAY, decay) * 0.01f;
        float drv01 = (float)LK_U8(lk, PL_DRIVE, drive) * 0.01f;
        float lvl01 = (float)LK_U8(lk, PL_LEVEL, level) * 0.01f;
        float pan   = (float)LK_S8(lk, PL_PAN, pan) * 0.02f; /* -1..+1 */
        float sa01  = (float)LK_U8(lk, PL_SEND_A, send_a) * 0.01f;
        float sb01  = (float)LK_U8(lk, PL_SEND_B, send_b) * 0.01f;
        uint8_t sub = LK_U8(lk, PL_SUB, sub);
        float tune_mod = 0.0f;

        if (c->lfo_dest != LD_NONE) {
            switch (c->lfo_dest) {
            case LD_BARK:   drv01 = fl_clamp(drv01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_K1:     k0    = fl_clamp(k0 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_K2:     k1    = fl_clamp(k1 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_K3:     k2    = fl_clamp(k2 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_K4:     k3    = fl_clamp(k3 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_DECAY:  dec01 = fl_clamp(dec01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_CUTOFF: cut01 = fl_clamp(cut01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_RESO:   res01 = fl_clamp(res01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_LEVEL:  lvl01 = fl_clamp(lvl01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_PAN:    pan   = fl_clamp(pan + lfo, -1.0f, 1.0f); break;
            case LD_SEND_A: sa01  = fl_clamp(sa01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_SEND_B: sb01  = fl_clamp(sb01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_PITCH:  tune_mod = lfo * 12.0f; break;
            default: break;
            }
        }
        /* Keep live AMP decay responsive to both live DECAY knob turns & LFO->DECAY */
        r->env_amp_mul = env_decay_mul_from_u8(dec01);

        /* Crescent exponential portamento (5ms..1.50s, tau = t * 0.35), stepped at 24/32-sample resolution */
        int gliding = 0;
        float gld_tau = 0.0f;
        if (r->has_pitch) {
            float diff = r->pitch_target - r->pitch_cur;
            if (fm_fabsf(diff) > 0.005f) {
                float t_s = fl_glide_time_s(LK_U8(lk, PL_GLIDE, glide));
                if (t_s <= 0.0005f) {
                    r->pitch_cur = r->pitch_target;
                } else {
                    gld_tau = t_s * 0.35f;
                    gliding = 1;
                }
            } else {
                r->pitch_cur = r->pitch_target;
            }
            r->note_f = r->pitch_cur;
        }
        int pitch_live = gliding || (tune_mod != 0.0f);
        float eff_note = fl_clamp(r->note_f + tune_mod, 12.0f, 116.0f);

        /* 1. Render raw mono machine block (sub-chunked at 24/32 samples while gliding for zero pitch zipper!) */
        if (mch_is_lxr(r->cur_mch)) {
            lxr_voice_t *lv = (lxr_voice_t *)r->eng;
            lxr_voice_set_params(lv, k0, k1, k2, k3);
            if (gliding) {
                uint32_t off = 0u;
                while (off < n) {
                    uint32_t ch = n - off; if (ch > 32u) ch = 32u;
                    float dt = (float)ch * (1.0f / 44100.0f);
                    r->pitch_cur += (r->pitch_target - r->pitch_cur) * (dt / (gld_tau + dt));
                    r->note_f = r->pitch_cur;
                    float en = fl_clamp(r->note_f + tune_mod, 12.0f, 116.0f);
                    lv->base_hz = fl_clamp(440.0f * fm_exp2f((en - 69.0f) * (1.0f / 12.0f)), 22.0f, 8000.0f);
                    PLAT_FAR(lxr_voice_render)(lv, v_tmp + off, ch);
                    off += ch;
                }
            } else {
                if (pitch_live)
                    lv->base_hz = fl_clamp(440.0f * fm_exp2f((eff_note - 69.0f) * (1.0f / 12.0f)), 22.0f, 8000.0f);
                PLAT_FAR(lxr_voice_render)(lv, v_tmp, n);
            }
            if (!lv->active) r->sounding = 0;
        } else if (r->cur_mch == MCH_SAMPLE) {
            sample_voice_t *sv = (sample_voice_t *)r->eng;
            if (gliding) {
                uint32_t off = 0u;
                while (off < n) {
                    uint32_t ch = n - off; if (ch > 32u) ch = 32u;
                    float dt = (float)ch * (1.0f / 44100.0f);
                    r->pitch_cur += (r->pitch_target - r->pitch_cur) * (dt / (gld_tau + dt));
                    r->note_f = r->pitch_cur;
                    float en = fl_clamp(r->note_f + tune_mod, 12.0f, 116.0f);
                    sv->rate = fl_clamp(fm_exp2f((en - 60.0f) * (1.0f / 12.0f)), 0.25f, 4.0f);
                    PLAT_FAR(sample_voice_render)(sv, v_tmp + off, ch);
                    off += ch;
                }
            } else {
                if (pitch_live)
                    sv->rate = fl_clamp(fm_exp2f((eff_note - 60.0f) * (1.0f / 12.0f)), 0.25f, 4.0f);
                PLAT_FAR(sample_voice_render)(sv, v_tmp, n);
            }
            if (!sv->active) r->sounding = 0;
        } else if (r->cur_mch == MCH_RIFTIA || r->cur_mch == MCH_SWARMZ ||
                   r->cur_mch == MCH_RAINS  || r->cur_mch == MCH_RINGY  ||
                   mch_is_plaits(r->cur_mch)) {
            /* Exact 24-sample block ring buffer (matches Crescent's voice_osc_fill_sub):
             * eliminates 172 Hz (256 % 24 = 16) remainder block-size modulation & glides smoothly every 0.54 ms! */
            float sub01 = fl_clamp((float)sub * 0.01f, 0.0f, 1.0f);
            if (r->cur_mch == MCH_RIFTIA) {
                osc_riftia_set_params((osc_riftia_t *)r->eng, k0, k1, k2, k3, 0.0f, sub01);
                if (pitch_live) osc_riftia_set_note((osc_riftia_t *)r->eng, eff_note);
            } else if (r->cur_mch == MCH_SWARMZ) {
                osc_swarmz_set_params((osc_swarmz_t *)r->eng, k0, k1, k2, k3, 0.5f, sub01);
                if (pitch_live) osc_swarmz_set_note((osc_swarmz_t *)r->eng, eff_note);
            } else if (r->cur_mch == MCH_RAINS) {
                osc_rains_set_params((osc_rains_t *)r->eng, k0, k1, k2, k3, 0.78f, sub01);
                if (pitch_live) osc_rains_set_note((osc_rains_t *)r->eng, eff_note);
            } else if (r->cur_mch == MCH_RINGY) {
                rings_voice_set_params(r->eng, k0, k1, k2, k3);
                if (pitch_live) rings_voice_set_note(r->eng, eff_note);
            } else {
                plaits_voice_set_params(r->eng, k0, k1, k2);
                if (pitch_live) plaits_voice_set_note(r->eng, eff_note);
            }
            float gld_a24 = gliding ? ((24.0f / 44100.0f) / (gld_tau + (24.0f / 44100.0f))) : 0.0f;
            uint32_t off = 0u;
            uint8_t pos = r->blk24_pos;
            while (off < n) {
                if (pos >= 24u) {
                    if (gliding) {
                        r->pitch_cur += (r->pitch_target - r->pitch_cur) * gld_a24;
                        r->note_f = r->pitch_cur;
                        float en = fl_clamp(r->note_f + tune_mod, 12.0f, 116.0f);
                        if (r->cur_mch == MCH_RIFTIA)      osc_riftia_set_note((osc_riftia_t *)r->eng, en);
                        else if (r->cur_mch == MCH_SWARMZ) osc_swarmz_set_note((osc_swarmz_t *)r->eng, en);
                        else if (r->cur_mch == MCH_RAINS)  osc_rains_set_note((osc_rains_t *)r->eng, en);
                        else if (r->cur_mch == MCH_RINGY)  rings_voice_set_note(r->eng, en);
                        else                               plaits_voice_set_note(r->eng, en);
                    }
                    if (r->cur_mch == MCH_RIFTIA)
                        osc_riftia_render((osc_riftia_t *)r->eng, r->blk24, 24, 44100.0f);
                    else if (r->cur_mch == MCH_SWARMZ)
                        osc_swarmz_render((osc_swarmz_t *)r->eng, r->blk24, 24, 44100.0f);
                    else if (r->cur_mch == MCH_RAINS)
                        osc_rains_render((osc_rains_t *)r->eng, r->blk24, 24, 44100.0f);
                    else if (r->cur_mch == MCH_RINGY)
                        rings_voice_render(r->eng, r->blk24, RINGS_RENDER_BLOCK);
                    else
                        plaits_voice_render(r->eng, r->blk24, PLAITS_RENDER_BLOCK, k3);
                    pos = 0u;
                }
                uint32_t avail = 24u - (uint32_t)pos;
                uint32_t take = n - off;
                if (take > avail) take = avail;
                memcpy(v_tmp + off, r->blk24 + pos, take * sizeof(float));
                pos = (uint8_t)(pos + take);
                off += take;
            }
            r->blk24_pos = pos;
        } else if (r->cur_mch == MCH_DRYAD) {
            dryad_t *dr = (dryad_t *)r->eng;
            dryad_set_params(dr, k0, k1, k2, k3, 0.25f, fl_clamp((float)sub * 0.01f, 0.0f, 1.0f));
            if (gliding) {
                uint32_t off = 0u;
                while (off < n) {
                    uint32_t ch = n - off; if (ch > 32u) ch = 32u;
                    float dt = (float)ch * (1.0f / 44100.0f);
                    r->pitch_cur += (r->pitch_target - r->pitch_cur) * (dt / (gld_tau + dt));
                    r->note_f = r->pitch_cur;
                    dryad_set_note(dr, fl_clamp(r->note_f + tune_mod, 12.0f, 116.0f));
                    dryad_render_osc(dr, v_tmp + off, ch, 44100.0f);
                    off += ch;
                }
            } else {
                if (pitch_live) dryad_set_note(dr, eff_note);
                dryad_render_osc(dr, v_tmp, n, 44100.0f);
            }
        } else if (r->cur_mch == MCH_TRYAD) {
            tryad_t *tr = (tryad_t *)r->eng;
            tryad_set_params(tr, k0, k1, k2, k3, 0.25f, fl_clamp((float)sub * 0.01f, 0.0f, 1.0f));
            if (gliding) {
                uint32_t off = 0u;
                while (off < n) {
                    uint32_t ch = n - off; if (ch > 32u) ch = 32u;
                    float dt = (float)ch * (1.0f / 44100.0f);
                    r->pitch_cur += (r->pitch_target - r->pitch_cur) * (dt / (gld_tau + dt));
                    r->note_f = r->pitch_cur;
                    tryad_set_note(tr, fl_clamp(r->note_f + tune_mod, 12.0f, 116.0f));
                    tryad_render_osc(tr, v_tmp + off, ch, 44100.0f);
                    off += ch;
                }
            } else {
                if (pitch_live) tryad_set_note(tr, eff_note);
                tryad_render_osc(tr, v_tmp, n, 44100.0f);
            }
        } else {
            memset(v_tmp, 0, n * sizeof(float));
        }

        /* Resolve BARK parameters (pre/post filter routing support) */
        uint8_t bmode = c->bark_mode < N_BARK ? c->bark_mode : BARK_BYPASS;
        float b_lvl  = (float)LK_U8(lk, PL_BARK_LVL, bark_level) * 0.01f;
        float b_bias = (float)LK_U8(lk, PL_BARK_BIAS, bark_bias) * 0.01f;
        float b_tone = (float)LK_U8(lk, PL_BARK_TONE, bark_tone) * 0.01f;
        float b_rm   = (float)((lk->mask & (1u << PL_BARK_RM)) ? lk->bark_rm : c->bark_rm_mix) * 0.01f;
        int bark_on  = (bmode != BARK_BYPASS) || (b_rm > 0.005f);
        int bark_pre = (c->bark_flags & 1u) != 0u;

        if (bark_on && bark_pre) {
            PLAT_FAR(bark_process_track)(r, bmode, drv01, b_lvl, b_bias, b_tone, b_rm,
                                         (float)c->bark_rm_freq * 0.01f, (float)c->bark_rm_wave * 0.01f,
                                         (c->bark_flags & 2u) != 0u, v_tmp, n);
        }

        /* 2. Per-track Crescent 6-mode Self-Oscillating Filter (lib/filter_multi.h, runs BEFORE VCA like Crescent!) */
        {
            uint8_t c_ftype = flt_type_to_multi(c->flt_type);
            float f_reso = flt_is_bipolar_reso(c->flt_type) ? ((res01 - 0.5f) * 2.0f) : res01;
            float flt_env_amt = ((float)LK_U8(lk, PL_FLT_ENV, flt_env) - 50.0f) * 0.016f;
            float keytrk_off  = ((float)c->flt_keytrk * 0.01f) * ((r->note_f - 60.0f) * (1.0f / 48.0f));
            int has_fenv = (flt_env_amt > 0.01f || flt_env_amt < -0.01f);
            int flt_bypass = (c->flt_type == FLT_LP24 || c->flt_type == FLT_LP12) &&
                             cut01 > 0.96f && res01 < 0.05f && !has_fenv && c->flt_keytrk == 0u;
            float ef = r->env_flt;
            if (!flt_bypass) {
                uint32_t step_n = (has_fenv && ef > 0.0005f) ? 64u : n;
                uint32_t off = 0u;
                while (off < n) {
                    uint32_t ch = n - off;
                    uint32_t j;
                    if (ch > step_n) ch = step_n;
                    float c_eff = fl_clamp(cut01 + flt_env_amt * ef + keytrk_off, 0.0f, 1.0f);
                    float hz = 20.0f * fm_exp2f(c_eff * 9.81378f); /* 20 Hz .. 18 kHz exact Crescent range */
                    filter_multi_set(&r->flt, c_ftype, hz, f_reso, 44100.0f);
                    PLAT_FAR(flt_multi_ram)(&r->flt, v_tmp + off, ch);
                    for (j = 0u; j < ch; j += 8u) ef *= r->env_flt_mul;
                    if (ef < 0.0005f) ef = 0.0f;
                    off += ch;
                }
            } else {
                uint32_t j;
                for (j = 0u; j < n; j += 8u) ef *= r->env_flt_mul;
                if (ef < 0.0005f) ef = 0.0f;
            }
            r->env_flt = ef;
            r->viz_env_flt = ef;
        }

        /* 3. Per-track AMP Envelope / VCA (AD / AHD / GATE + tempo-synced Note Length; cleanly shapes self-oscillation!) */
        int self_enveloped = mch_is_lxr(r->cur_mch) || (r->cur_mch == MCH_SAMPLE) ||
                             r->cur_mch == MCH_PL_BD || r->cur_mch == MCH_PL_SD ||
                             r->cur_mch == MCH_PL_HH;
        uint8_t emode = c->env_mode;
        uint8_t use_nl = r->use_note_len;
        float curve01 = (float)c->env_curve * 0.01f;
        int shape_amp = (!self_enveloped) || use_nl || (r->env_stage == 1u) || (emode == EMODE_GATE) ||
                        (dec01 < 0.96f) || (c->hold > 0u);
        {
            float ea = r->env_amp, emul = r->env_amp_mul, eatk = r->env_atk_rate, vel = r->vel;
            uint8_t stg = r->env_stage; /* 0=off, 1=atk, 2=hold/gate, 3=decay */
            uint32_t hleft = r->env_hold_left;
            uint32_t gleft = r->gate_samples_left;
            if (shape_amp) {
                float vel_g = self_enveloped ? 1.0f : vel;
                int do_curve = (curve01 < 0.44f || curve01 > 0.56f);
                float c_mix = (curve01 - 0.5f) * 2.0f;
                for (i = 0; i < n; i++) {
                    if (use_nl && r->gate && gleft != 0xFFFFFFFFu) {
                        if (gleft > 0u) gleft--;
                        if (gleft == 0u) r->gate = 0u;
                    }
                    if (stg == 1u) {
                        ea += eatk;
                        if (ea >= 1.0f) {
                            ea = 1.0f;
                            stg = (use_nl || hleft > 0u || emode == EMODE_GATE) ? 2u : 3u;
                        }
                    } else if (stg == 2u) {
                        if (use_nl || emode == EMODE_GATE) {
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
                        float g2 = g * g;
                        g = (c_mix < 0.0f) ? (g + (-c_mix) * (g2 - g))
                                           : (g + c_mix * ((2.0f * g - g2) - g));
                    }
                    v_tmp[i] *= g * vel_g;
                }
                if (stg == 3u && ea < 0.002f) {
                    /* Clean 1-block fade-out below -54 dB so silent voices release CPU immediately! */
                    float fade = 1.0f, df = 1.0f / (float)n;
                    for (i = 0; i < n; i++) { v_tmp[i] *= fade; fade -= df; }
                    ea = 0.0f;
                    stg = 0u;
                    r->sounding = 0;
                }
            }
            r->env_amp = ea;
            r->env_stage = stg;
            r->env_hold_left = hleft;
            r->gate_samples_left = gleft;
            r->viz_env_amp = ea;
        }

        /* 4. Per-track Insert FX: Crescent BARK (Post-Filter default, runs in SRAM!) */
        if (bark_on && !bark_pre) {
            PLAT_FAR(bark_process_track)(r, bmode, drv01, b_lvl, b_bias, b_tone, b_rm,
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
                r->sel_wave[i] = fl_clamp(v_tmp[i << 2], -1.0f, 1.0f);
            }
            r->sel_wave_valid = 1u;
        }
        r->viz_peak = pk > r->viz_peak ? pk : r->viz_peak * 0.86f;

        /* Fast-attack / slow-release per-track CPU % (Q8.8) stored privately in trk_rt[t] */
        {
            uint32_t dt = plat_ticks24() - tt0;
            uint32_t q8 = (uint32_t)((float)dt * inv_budget_q8);
            if (q8 > 65000u) q8 = 65000u;
            uint32_t prev_q8 = r->cpu_q8;
            if (prev_q8 == 0u) r->cpu_q8 = (uint16_t)q8;
            else if (q8 > prev_q8) r->cpu_q8 = (uint16_t)((prev_q8 + q8) >> 1);
            else r->cpu_q8 = (uint16_t)((prev_q8 * 15u + q8) >> 4);
        }
    }
}

void voice_publish_viz(void)
{
    int t;
    for (t = 0; t < N_TRACKS; t++) {
        trk_rt_t *r = &trk_rt[t];
        g_vviz.peak[t]       = r->viz_peak;
        g_vviz.env_amp[t]    = r->viz_env_amp;
        g_vviz.env_flt[t]    = r->viz_env_flt;
        g_vviz.lfo_val[t]    = r->viz_lfo_val;
        g_vviz.lfo_ph[t]     = r->viz_lfo_ph;
        if (r->has_pitch) g_vviz.note[t] = r->note_f;
        g_vviz.trk_cpu_q8[t] = r->cpu_q8;
        if (r->sel_wave_valid) {
            memcpy(g_vviz.wave, r->sel_wave, sizeof(g_vviz.wave));
            r->sel_wave_valid = 0u;
        }
    }
}

void voice_render_block(const pattern_t *pat, uint16_t tempo_bpm, int sel_trk,
                        float *dry_l, float *dry_r,
                        float *send_a_l, float *send_a_r,
                        float *send_b_l, float *send_b_r,
                        float *sc_mono, uint32_t n)
{
    uint8_t am = 0u;
    int t;
    voice_sync_kit(pat);
    voice_render_mask(pat, tempo_bpm, 0xFFu, sel_trk, v_tmp_default,
                      dry_l, dry_r, send_a_l, send_a_r, send_b_l, send_b_r, sc_mono, n);
    voice_publish_viz();
    for (t = 0; t < N_TRACKS; t++) if (trk_rt[t].sounding) am |= (uint8_t)(1u << t);
    g_vviz.active_mask = am;
}
