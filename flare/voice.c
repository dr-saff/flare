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

sample_bank_t       g_sbank;
sample_gran_cache_t g_sgran;
voice_viz_t         g_vviz;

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

static float    g_step_samples  = 5334.677f; /* 16th-note duration at 124 BPM */
static uint32_t g_seq_tick      = 0u;        /* active 16th-note tick index (0, 1, 2, ...) */
static float    g_seq_tick_frac = 0.0f;      /* fractional position 0..1 inside current 16th tick */
static uint8_t  g_seq_running   = 0u;        /* 1 while sequencer transport is running */
static uint8_t  cur_scale       = SCALE_12TET;
static uint8_t  cur_scale_root  = 0u;

void voice_set_step_samples(float step_samps)
{
    if (step_samps >= 400.0f && step_samps <= 180000.0f) {
        g_step_samples = step_samps;
        plaits_voice_set_tempo((44100.0f * 15.0f) / g_step_samples);
    }
}

void voice_set_seq_clock(uint32_t tick, float tick_frac, uint8_t running)
{
    g_seq_tick = tick;
    if (tick_frac < 0.0f) tick_frac = 0.0f;
    else if (tick_frac > 0.9999f) tick_frac = 0.9999f;
    g_seq_tick_frac = tick_frac;
    g_seq_running = running;
}

/* Verbatim Crescent microtonal & non-tempered scales (GLO SCALE): deci-cent (0.1c) tables for
 * periodic scales + equal-step intervals for non-12-EDO / non-octave scales. Anchored at C4 + root. */
float voice_scale_note_f(int8_t note)
{
    static const float STEP_ST[5] = {
        12.0f / 19.0f,         /* SCALE_19EDO */
        0.5f,                  /* SCALE_24EDO */
        12.0f / 31.0f,         /* SCALE_31EDO */
        19.0195500f / 13.0f,   /* SCALE_BOHLEN_P: 12 * log2(3) / 13 */
        0.78f,                 /* SCALE_CARLOS_A */
    };
    static const int16_t TBL12[6][12] = {
        { 0, 1050, 2039, 2975, 3863, 4708, 5513, 7020, 8405, 9059,  9688, 10883 }, /* HARMONIC */
        { 0, 1117, 2039, 3156, 3863, 4980, 5902, 7020, 8137, 8844, 10176, 10883 }, /* JUST */
        { 0, 1500, 2000, 3000, 3500, 5000, 6000, 7000, 8000, 8500, 10000, 10500 }, /* MAQAM */
        { 0,  760, 1932, 3103, 3863, 5034, 5795, 6966, 7726, 8897, 10068, 10829 }, /* MEANTONE */
        { 0,  902, 2039, 2941, 4078, 4980, 6117, 7020, 7922, 9059,  9961, 11098 }, /* PYTHAG */
        { 0,  902, 1922, 2941, 3902, 4980, 5883, 6961, 7922, 8883,  9961, 10922 }, /* WERCK3 */
    };
    static const int16_t TBL_PELOG[7]   = { 0, 1200, 2700, 5400, 6700, 7850, 9500 };
    static const int16_t TBL_SLENDRO[5] = { 0, 2400, 4850, 7250, 9650 };
    const int16_t *tbl;
    int period = 12, ref, rel, oct, deg;
    float span_c = 1200.0f;

    if (cur_scale == SCALE_12TET || note < 0) return (float)note;
    ref = 60 + (int)(cur_scale_root % 12u);
    rel = (int)note - ref;
    if (cur_scale <= SCALE_CARLOS_A)
        return (float)ref + (float)rel * STEP_ST[cur_scale - 1u];
    if (cur_scale == SCALE_PELOG) {
        tbl = TBL_PELOG;
        period = 7;
    } else if (cur_scale == SCALE_SLENDRO) {
        tbl = TBL_SLENDRO;
        period = 5;
        span_c = 1210.0f;
    } else if (cur_scale <= SCALE_WERCK3) {
        int ti = (int)cur_scale - SCALE_HARMONIC;
        if (cur_scale > SCALE_PELOG) ti--;
        if (cur_scale > SCALE_SLENDRO) ti--;
        tbl = TBL12[ti];
    } else {
        return (float)note;
    }
    oct = rel >= 0 ? (rel / period) : ((rel - period + 1) / period);
    deg = rel - oct * period;
    return (float)ref + ((float)oct * span_c + (float)tbl[deg] * 0.1f) * 0.01f;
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
    int8_t   raw_note;
    float    raw_tune;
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
    /* Click-free instrument swap / choke fade-out ramp (128 samples = 2.9 ms) */
    float    last_l, last_r;
    float    declick_l, declick_r;
    uint16_t declick_left;
    /* Per-track Crescent 6-mode self-oscillating filter (lib/filter_multi.h) */
    filter_multi_t flt;
    /* Per-track Crescent BARK state (28 bytes/track!) */
    float    bark_hp1, bark_hp2, bark_lp;
    float    crush_hold, crush_cnt;
    float    bark_sag, rm_ph;
    /* Per-track Crescent LFO (ASR, SQUARE, STEPS, TRIANGLE, WARBLY) */
    marbles_rseq_t lfo_mb_seq;
    float    lfo_ph;
    float    lfo_val;
    float    lfo_step_phase;
    float    lfo_step_target;
    float    lfo_step_out;
    float    lfo_asr_t;
    float    lfo_fade_env;
    uint32_t lfo_sync_slot;
    uint32_t rng;
    uint8_t  lfo_st_pos;
    uint8_t  lfo_oneshot_done;
    uint8_t  lfo_mb_inited;
    uint8_t  lfo_sync_armed;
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

void voice_set_scale(uint8_t scale, uint8_t root)
{
    uint8_t ns = scale < N_SCALE ? scale : SCALE_12TET;
    uint8_t nr = root % 12u;
    int t;
    if (ns == cur_scale && nr == cur_scale_root) return;
    cur_scale = ns;
    cur_scale_root = nr;
    for (t = 0; t < N_TRACKS; t++) {
        trk_rt_t *r = &trk_rt[t];
        if (!r->sounding || !r->has_pitch) continue;
        float tn = voice_scale_note_f(r->raw_note) + r->raw_tune;
        if (tn < 12.0f) tn = 12.0f; else if (tn > 116.0f) tn = 116.0f;
        r->pitch_target = tn;
        r->pitch_cur = tn;
        r->note_f = tn;
        g_vviz.note[t] = tn;
    }
}

void voice_lfo_sync_play_start(void)
{
    int t;
    for (t = 0; t < N_TRACKS; t++) {
        trk_rt[t].lfo_sync_armed = 0u;
        trk_rt[t].lfo_sync_slot = 0u;
    }
}

static inline void arm_declick(trk_rt_t *r)
{
    if (fm_fabsf(r->last_l) > 1e-4f || fm_fabsf(r->last_r) > 1e-4f) {
        r->declick_l += r->last_l;
        r->declick_r += r->last_r;
        r->declick_left = 128u;
    }
    r->last_l = 0.0f;
    r->last_r = 0.0f;
}

static inline void reset_track_post_fx(trk_rt_t *r)
{
    filter_multi_reset(&r->flt);
    r->bark_hp1 = r->bark_hp2 = r->bark_lp = 0.0f;
    r->bark_sag = 0.0f;
    r->crush_hold = 0.0f;
    r->crush_cnt = 0.0f;
}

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
    case MCH_LXR_CYM:     return align16((uint32_t)sizeof(lxr_voice_t));
    case MCH_SAMPLE:      return align16((uint32_t)sizeof(sample_voice_t));
    case MCH_RIFTIA:      return align16((uint32_t)sizeof(osc_riftia_t));
    case MCH_SWARMZ:      return align16((uint32_t)sizeof(osc_swarmz_t));
    case MCH_RAINS:       return align16((uint32_t)sizeof(osc_rains_t));
    case MCH_DRYAD:       return align16((uint32_t)sizeof(dryad_t));
    case MCH_TRYAD:       return align16((uint32_t)sizeof(tryad_t));
    case MCH_RINGY:       return align16((uint32_t)PLAITS_VOICE_BYTES);
    case MCH_PL_PARTICLE: return align16((uint32_t)PLAITS_VOICE_BYTES);
    case MCH_PL_STRING:   return 16128u;
    case MCH_PL_SPEECH:   return 15360u;
    case MCH_PL_SIXOP1:
    case MCH_PL_SIXOP2:
    case MCH_PL_SIXOP3:   return 11776u;
    case MCH_PL_STRMCH:   return 5120u;
    default:              return 3072u; /* remaining 17 Plaits engines each <= 3072 B */
    }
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
        plaits_voice_set_engine(r->eng, mch_to_plaits_eng(mch));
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
        arm_declick(&trk_rt[t]);
        reset_track_post_fx(&trk_rt[t]);
        trk_rt[t].eng = track_arena + off;
        trk_rt[t].eng_bytes = need;
        trk_rt[t].sounding = 0;
        trk_rt[t].has_pitch = 0;
        trk_rt[t].env_amp = 0.0f;
        trk_rt[t].env_stage = 0u;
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
        trk_rt[t].lfo_fade_env = 1.0f;
        marbles_rseq_init(&trk_rt[t].lfo_mb_seq, 8u, &trk_rt[t].rng);
        trk_rt[t].lfo_mb_inited = 1u;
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
                /* Fast in-place single-track swap with click-free fade-out, without disturbing the other 7 tracks! */
                arm_declick(&trk_rt[t]);
                reset_track_post_fx(&trk_rt[t]);
                trk_rt[t].sounding = 0;
                trk_rt[t].has_pitch = 0;
                trk_rt[t].env_amp = 0.0f;
                trk_rt[t].env_stage = 0u;
                init_track_engine(t, mch, pat->trk[t].sub);
                g_vviz.trk_cpu_q8[t] = 0u;
                changed = 1;
            } else {
                need_rebuild = 1;
                break;
            }
        }
        if (trk_rt[t].cur_mch == MCH_RINGY && trk_rt[t].cur_sub != pat->trk[t].sub) {
            arm_declick(&trk_rt[t]);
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
    /* Max decay (100 -> INF) holds indefinitely without decaying to silence */
    if (dec01 >= 0.995f) return 1.0f;
    /* Musical decay-to-silence time (0.025 s .. 6.5 s) so drums stay snappy while
     * Ringy / Dryads / Tryads / Swarmz / Riftia / Rains bloom and resonate naturally like Crescent! */
    float dec_s = 0.025f + dec01 * dec01 * 6.50f;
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

    /* Choke other tracks sharing the same non-zero choke group (with smooth de-click ramp) */
    if (c->choke != 0u) {
        int o;
        for (o = 0; o < N_TRACKS; o++) {
            if (o != trk && pat->trk[o].choke == c->choke && trk_rt[o].sounding) {
                arm_declick(&trk_rt[o]);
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

    int8_t raw_n = (int8_t)fl_clamp(note_st + 0.5f, 0.0f, 127.0f);
    float tune_off = (float)eff_tune;
    if (r->cur_mch == MCH_SAMPLE && c->smpl_mode == SMODE_PLAY) {
        tune_off += ((float)eff_k0 - 50.0f) * 0.24f;
    }
    r->raw_note = raw_n;
    r->raw_tune = tune_off;
    float n_st = ((cur_scale == SCALE_12TET) ? note_st : voice_scale_note_f(raw_n)) + tune_off;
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
        /* True legato glide: keep AMP/FLT envelopes, blk24 ring, and oscillator phase running without re-attack! */
        /* Non-legato LFO modes (NOTE, FREE RST) still reset; legato LFO modes (NOTE LEG, FREE LEG) and ASR hold smoothly. */
        if ((c->lfo_mode == LMODE_NOTE || c->lfo_mode == LMODE_FREE_RST) && c->lfo_wave != LW_ASR) {
            r->lfo_ph = 0.0f;
            r->lfo_asr_t = 0.0f;
            r->lfo_oneshot_done = 0u;
            r->lfo_fade_env = (c->lfo_fade > 0) ? 0.0f : 1.0f;
        }
        g_vviz.legato_cnt[trk]++;
        if (r->env_stage == 3u && (r->use_note_len || r->env_hold_left > 0u || c->env_mode == EMODE_GATE)) {
            r->env_stage = 2u;
        } else if (r->env_stage == 2u && !r->use_note_len && r->env_hold_left == 0u && c->env_mode != EMODE_GATE && r->midi_held == 0u) {
            r->env_stage = 3u;
        }
        if (mch_is_lxr(r->cur_mch)) {
            lxr_voice_set_params((lxr_voice_t *)r->eng, k0, k1, k2, k3);
        } else if (r->cur_mch == MCH_SAMPLE && c->smpl_mode != SMODE_PLAY) {
            sample_voice_set_gran((sample_voice_t *)r->eng, c->smpl_mode, k0, k1, k2, k3, r->note_f);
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

    /* Exact Crescent LFO note-on trigger/reset (FREE never resets; NOTE/NOTE LEG/FREE RST/FREE LEG reset) */
    if (c->lfo_mode != LMODE_FREE) {
        int leg_hold = lfo_is_legato_mode(c->lfo_mode) && was_overlap;
        if (!leg_hold) {
            r->lfo_ph = 0.0f;
            r->lfo_asr_t = 0.0f;
            r->lfo_oneshot_done = 0u;
            r->lfo_fade_env = (c->lfo_fade > 0) ? 0.0f : 1.0f;
        }
    } else if (c->lfo_fade != 0) {
        r->lfo_fade_env = (c->lfo_fade > 0) ? 0.0f : 1.0f;
    }

    if (mch_is_lxr(r->cur_mch)) {
        lxr_voice_t *lv = (lxr_voice_t *)r->eng;
        lxr_voice_set_params(lv, k0, k1, k2, k3);
        lxr_voice_trigger(lv, r->note_f, dec01, r->vel);
    } else if (r->cur_mch == MCH_SAMPLE) {
        uint8_t sm = c->smpl_mode < N_SMODE ? c->smpl_mode : SMODE_PLAY;
        sample_voice_trigger_ex((sample_voice_t *)r->eng, &g_sbank, eff_sub, sm, r->note_f, k0, k1, k2, k3, r->vel);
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
        arm_declick(&trk_rt[t]);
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
        reset_track_post_fx(&trk_rt[t]);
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

void voice_lfo_reset(int trk)
{
    if (trk < 0 || trk >= N_TRACKS) return;
    trk_rt_t *r = &trk_rt[trk];
    r->lfo_ph = 0.0f;
    r->lfo_asr_t = 0.0f;
    r->lfo_oneshot_done = 0u;
    r->lfo_fade_env = 1.0f;
    r->lfo_sync_armed = 0u;
}

const marbles_rseq_t *voice_lfo_viz_info(int trk, uint8_t *out_st_pos, float *out_step_ph,
                                         float *out_fade_env, uint8_t *out_oneshot_done)
{
    if (trk < 0 || trk >= N_TRACKS) trk = 0;
    const trk_rt_t *r = &trk_rt[trk];
    if (out_st_pos) *out_st_pos = r->lfo_st_pos;
    if (out_step_ph) *out_step_ph = r->lfo_step_phase;
    if (out_fade_env) *out_fade_env = r->lfo_fade_env;
    if (out_oneshot_done) *out_oneshot_done = r->lfo_oneshot_done;
    return &r->lfo_mb_seq;
}

static inline float fl_lfo_asr_at(float t, float a, float s, float rel)
{
    if (t < a) return a > 1e-5f ? (t / a) : 1.0f;
    t -= a;
    if (t < s) return 1.0f;
    t -= s;
    if (t < rel) return rel > 1e-5f ? (1.0f - t / rel) : 0.0f;
    return 0.0f;
}

static float lfo_step_block(trk_rt_t *r, const track_cfg_t *c, uint16_t tempo_bpm, uint32_t n)
{
    uint8_t rate_u = (r->lk.mask & (1u << PL_LFO_RATE)) ? r->lk.lfo_rate : c->lfo_rate;
    int8_t  dep_i  = (r->lk.mask & (1u << PL_LFO_DEPTH)) ? r->lk.lfo_depth : c->lfo_depth;
    float depth = (float)dep_i * 0.01f;
    float bpm = (tempo_bpm >= 20u && tempo_bpm <= 300u) ? (float)tempo_bpm : 120.0f;
    float dt_s = (float)n * (1.0f / 44100.0f);
    uint8_t sh = c->lfo_wave < N_LW ? c->lfo_wave : LW_TRI;
    int oneshot = lfo_is_oneshot(c->lfo_mode);
    float out = 0.0f;

    if (sh == LW_ASR) {
        float a = fl_lfo_asr_time_s(c->lfo_asr_a, 0);
        float s = fl_lfo_asr_time_s(c->lfo_asr_s, 1);
        float rel = fl_lfo_asr_time_s(c->lfo_asr_r, 0);
        float per = a + s + rel;
        if (per < 0.010f) per = 0.010f;
        if (oneshot) {
            if (r->lfo_oneshot_done) {
                out = 0.0f;
                r->viz_lfo_ph = 1.0f;
            } else {
                float v = fl_lfo_asr_at(r->lfo_asr_t, a, s, rel);
                r->lfo_asr_t += dt_s;
                if (r->lfo_asr_t >= per) { r->lfo_asr_t = per; r->lfo_oneshot_done = 1u; }
                out = v * depth; /* unipolar one-shot: rests cleanly at 0 between triggers */
                r->viz_lfo_ph = fl_clamp(r->lfo_asr_t / per, 0.0f, 1.0f);
            }
        } else {
            r->lfo_asr_t += dt_s;
            if (r->lfo_asr_t >= per) r->lfo_asr_t -= per;
            if (r->lfo_asr_t >= per || r->lfo_asr_t < 0.0f) r->lfo_asr_t = 0.0f;
            float v = fl_lfo_asr_at(r->lfo_asr_t, a, s, rel);
            out = (v * 2.0f - 1.0f) * depth;
            r->viz_lfo_ph = fl_clamp(r->lfo_asr_t / per, 0.0f, 1.0f);
        }
        r->lfo_val = out;
        r->viz_lfo_val = out;
        return out;
    }

    if (sh == LW_WARBLY || sh == LW_STEPS) {
        int do_step = 0;
        int snap_out = 0;
        float rate01 = (float)rate_u * 0.01f;
        int is_synced = (sh == LW_STEPS) || (rate01 < 0.495f);

        if (g_seq_running && is_synced) {
            /* Phase-lock directly to the quantized sequencer beat clock so steps land on exact notes! */
            float div_qn;
            if (sh == LW_WARBLY) {
                div_qn = MOD_SYNC_QN[fl_mod_hybrid_sync_idx(rate01)];
            } else {
                int di = ((int)rate_u * (N_LFODIV - 1) + 50) / 100;
                if (di < 0) di = 0; else if (di >= N_LFODIV) di = N_LFODIV - 1;
                div_qn = LFODIV_QN[di];
            }
            float seq_qn = ((float)g_seq_tick + g_seq_tick_frac) * 0.25f;
            float pos = seq_qn / div_qn + 1e-4f;
            uint32_t slot = (pos >= 0.0f) ? (uint32_t)fm_floorf(pos) : 0u;
            float frac = pos - (float)slot;
            r->lfo_step_phase = fl_clamp(frac, 0.0f, 0.9999f);
            if (!r->lfo_sync_armed || slot != r->lfo_sync_slot) {
                snap_out = !r->lfo_sync_armed;
                r->lfo_sync_slot = slot;
                r->lfo_sync_armed = 1u;
                do_step = 1;
            }
        } else {
            float per_s;
            r->lfo_sync_armed = 0u;
            if (sh == LW_WARBLY) {
                per_s = fl_mod_hybrid_period_s(rate01, bpm);
            } else {
                int di = ((int)rate_u * (N_LFODIV - 1) + 50) / 100;
                if (di < 0) di = 0; else if (di >= N_LFODIV) di = N_LFODIV - 1;
                per_s = LFODIV_QN[di] * (60.0f / bpm);
            }
            if (per_s < 0.012f) per_s = 0.012f;
            r->lfo_step_phase += dt_s / per_s;
            if (r->lfo_step_phase >= 1.0f) {
                r->lfo_step_phase -= fm_floorf(r->lfo_step_phase);
                do_step = 1;
            }
        }

        if (do_step) {
            if (sh == LW_STEPS) {
                uint8_t L = (c->lfo_st_len >= 1u && c->lfo_st_len <= 16u) ? c->lfo_st_len : 8u;
                r->lfo_st_pos = (g_seq_running && is_synced)
                              ? (uint8_t)(r->lfo_sync_slot % (uint32_t)L)
                              : (uint8_t)((r->lfo_st_pos + 1u) % L);
                r->lfo_step_target = (float)c->lfo_st_val[r->lfo_st_pos] * 0.01f;
            } else {
                uint8_t L = (c->lfo_mb_len >= 1u && c->lfo_mb_len <= MARBLES_MAX_LEN) ? c->lfo_mb_len : 8u;
                if (!r->lfo_mb_inited) {
                    marbles_rseq_init(&r->lfo_mb_seq, L, &r->rng);
                    r->lfo_mb_inited = 1u;
                }
                marbles_rseq_set_length(&r->lfo_mb_seq, L);
                float dv = (float)c->lfo_mb_dv * 0.01f;
                float bias = (float)c->lfo_mb_bias * 0.01f;
                float spread = fm_fabsf(depth);
                float u = marbles_rseq_next(&r->lfo_mb_seq, dv, &r->rng);
                float shaped = marbles_shape(u, spread, bias) * 2.0f - 1.0f;
                r->lfo_step_target = (depth < 0.0f) ? -shaped : shaped;
            }
        }
        /* Snap cleanly on beat 0 arm, otherwise smooth ~3 ms anti-click step slew */
        if (snap_out) {
            r->lfo_step_out = r->lfo_step_target;
        } else {
            float alpha = fl_clamp(dt_s * (1.0f / 0.003f), 0.05f, 0.85f);
            r->lfo_step_out += (r->lfo_step_target - r->lfo_step_out) * alpha;
        }
        /* WARBLY: SPREAD IS the depth (0% holds still), exact Crescent/Marbles behavior */
        out = r->lfo_step_out * (sh == LW_WARBLY ? 1.0f : depth);
        r->lfo_val = out;
        r->viz_lfo_ph = r->lfo_step_phase;
        r->viz_lfo_val = out;
        return out;
    }

    /* TRIANGLE / SQUARE: exact Crescent rate (HZ 0.02..20 Hz or 16-div SYNC) + 5 modes + bipolar FADE */
    float hz, sync_qn = 1.0f;
    if (c->lfo_sync) {
        int sd = ((int)rate_u * (N_LFOSYNC - 1) + 50) / 100;
        if (sd < 0) sd = 0; else if (sd >= N_LFOSYNC) sd = N_LFOSYNC - 1;
        sync_qn = LFO_SYNC_QN[sd];
        hz = (bpm * (1.0f / 60.0f)) / sync_qn;
    } else {
        float rate01 = (float)rate_u * 0.01f;
        hz = 0.02f * fm_exp2f(rate01 * 9.965784f); /* 0.02 Hz .. 20.0 Hz exact Crescent range */
    }

    float v = 0.0f;
    if (oneshot) {
        if (r->lfo_oneshot_done) {
            v = 0.0f;
        } else {
            float p = r->lfo_ph;
            v = (sh == LW_SQR)
                ? (p < 0.5f ? 1.0f : -1.0f)
                : (p < 0.25f ? (4.0f * p)
                   : (p < 0.75f ? (2.0f - 4.0f * p) : (4.0f * p - 4.0f)));
            r->lfo_ph += hz * dt_s;
            if (r->lfo_ph >= 1.0f) { r->lfo_ph = 1.0f; r->lfo_oneshot_done = 1u; }
        }
    } else {
        if (c->lfo_sync && c->lfo_mode == LMODE_FREE && g_seq_running) {
            float pos = (((float)g_seq_tick + g_seq_tick_frac) * 0.25f) / sync_qn;
            r->lfo_ph = pos - fm_floorf(pos);
        } else {
            r->lfo_ph += hz * dt_s;
            if (r->lfo_ph >= 1.0f) r->lfo_ph -= fm_floorf(r->lfo_ph);
        }
        float p = r->lfo_ph;
        v = (sh == LW_SQR) ? (p < 0.5f ? 1.0f : -1.0f) : (4.0f * fm_fabsf(p - 0.5f) - 1.0f);
    }

    if (c->lfo_fade != 0) {
        float f01 = (float)c->lfo_fade * 0.01f;
        float f_dt = dt_s / fl_lfo_fade_time_s(f01);
        if (f01 > 0.0f) {
            r->lfo_fade_env += f_dt;
            if (r->lfo_fade_env > 1.0f) r->lfo_fade_env = 1.0f;
        } else {
            r->lfo_fade_env -= f_dt;
            if (r->lfo_fade_env < 0.0f) r->lfo_fade_env = 0.0f;
        }
    } else {
        r->lfo_fade_env = 1.0f;
    }

    out = v * depth * r->lfo_fade_env;
    r->lfo_val = out;
    r->viz_lfo_ph = r->lfo_ph;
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

float fl_bark_drive_gain(uint8_t mode, float k0)
{
    if (mode == BARK_BYPASS || mode >= N_BARK) return 1.0f;
    return bark_drive_gain(mode, k0);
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

        /* Smooth 128-sample de-click fade-out from instrument swap or choke (runs even when idle) */
        if (r->declick_left > 0u) {
            uint32_t dl = r->declick_left;
            uint32_t cnt = (dl < n) ? dl : n;
            float cur_l = r->declick_l, cur_r = r->declick_r;
            float step_l = cur_l / (float)dl;
            float step_r = cur_r / (float)dl;
            for (i = 0; i < cnt; i++) {
                cur_l -= step_l;
                cur_r -= step_r;
                dry_l[i] += cur_l;
                dry_r[i] += cur_r;
            }
            r->declick_left = (uint16_t)(dl - cnt);
            r->declick_l = (r->declick_left > 0u) ? cur_l : 0.0f;
            r->declick_r = (r->declick_left > 0u) ? cur_r : 0.0f;
        }

        /* Always allow sidechain tap on T1/T2 even when track is muted (ghost sidechain!) */
        int is_sc = (sc_src == SC_T1 && t == 0) ||
                    (sc_src == SC_T2 && t == 1) ||
                    (sc_src == SC_T1_T2 && (t == 0 || t == 1));
        if (!r->sounding || !r->eng || (c->muted && !is_sc)) {
            r->last_l = 0.0f;
            r->last_r = 0.0f;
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
        float k0      = (float)LK_U8(lk, PL_K1, k[0]) * 0.01f;
        float k1      = (float)LK_U8(lk, PL_K2, k[1]) * 0.01f;
        float k2      = (float)LK_U8(lk, PL_K3, k[2]) * 0.01f;
        float k3      = (float)LK_U8(lk, PL_K4, k[3]) * 0.01f;
        float sub01   = fl_clamp((float)LK_U8(lk, PL_SUB, sub) * 0.01f, 0.0f, 1.0f);
        float cut01   = (float)LK_U8(lk, PL_CUTOFF, cutoff) * 0.01f;
        float res01   = (float)LK_U8(lk, PL_RESO, reso) * 0.01f;
        float fenv01  = (float)LK_U8(lk, PL_FLT_ENV, flt_env) * 0.01f;
        float fdec01  = (float)LK_U8(lk, PL_FLT_DEC, flt_dec) * 0.01f;
        float keyt01  = (float)c->flt_keytrk * 0.01f;
        float gld01   = (float)LK_U8(lk, PL_GLIDE, glide) * 0.01f;
        float atk01   = (float)LK_U8(lk, PL_ATK, atk) * 0.01f;
        float dec01   = (float)LK_U8(lk, PL_DECAY, decay) * 0.01f;
        float curve01 = (float)c->env_curve * 0.01f;
        float drv01   = (float)LK_U8(lk, PL_DRIVE, drive) * 0.01f;
        float b_lvl   = (float)LK_U8(lk, PL_BARK_LVL, bark_level) * 0.01f;
        float b_bias  = (float)LK_U8(lk, PL_BARK_BIAS, bark_bias) * 0.01f;
        float b_tone  = (float)LK_U8(lk, PL_BARK_TONE, bark_tone) * 0.01f;
        float b_rm    = (float)((lk->mask & (1u << PL_BARK_RM)) ? lk->bark_rm : c->bark_rm_mix) * 0.01f;
        float lvl01   = (float)LK_U8(lk, PL_LEVEL, level) * 0.01f;
        float pan     = (float)LK_S8(lk, PL_PAN, pan) * 0.02f; /* -1..+1 */
        float sa01    = (float)LK_U8(lk, PL_SEND_A, send_a) * 0.01f;
        float sb01    = (float)LK_U8(lk, PL_SEND_B, send_b) * 0.01f;
        float tune_mod = 0.0f;

        if (c->lfo_dest != LD_NONE) {
            switch (c->lfo_dest) {
            case LD_BARK_BIAS: b_bias  = fl_clamp(b_bias  + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_BARK_DRV:  drv01   = fl_clamp(drv01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_BARK_LVL:  b_lvl   = fl_clamp(b_lvl   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_BARK_RM:   b_rm    = fl_clamp(b_rm    + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_BARK_TONE: b_tone  = fl_clamp(b_tone  + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_ENV_ATK:   atk01   = fl_clamp(atk01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_ENV_CRV:   curve01 = fl_clamp(curve01 + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_ENV_DEC:   dec01   = fl_clamp(dec01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_ENV_HOLD: {
                if (r->env_stage == 2u && !r->use_note_len && c->env_mode == EMODE_AHD && lfo < -0.25f) {
                    uint32_t dec_h = (uint32_t)((-lfo) * (float)n * 2.0f);
                    r->env_hold_left = (r->env_hold_left > dec_h) ? (r->env_hold_left - dec_h) : 0u;
                }
                break;
            }
            case LD_FLT_CUT:   cut01   = fl_clamp(cut01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_FLT_DEC:   fdec01  = fl_clamp(fdec01  + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_FLT_ENV:   fenv01  = fl_clamp(fenv01  + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_FLT_GLD:   gld01   = fl_clamp(gld01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_FLT_KEY:   keyt01  = fl_clamp(keyt01  + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_FLT_RES:   res01   = fl_clamp(res01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_MIX_LVL:   lvl01   = fl_clamp(lvl01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_MIX_PAN:   pan     = fl_clamp(pan     + lfo,       -1.0f, 1.0f); break;
            case LD_MIX_SA:    sa01    = fl_clamp(sa01    + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_MIX_SB:    sb01    = fl_clamp(sb01    + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_OSC_K1:    k0      = fl_clamp(k0      + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_OSC_K2:    k1      = fl_clamp(k1      + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_OSC_K3:    k2      = fl_clamp(k2      + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_OSC_K4:    k3      = fl_clamp(k3      + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_OSC_KA:    sub01   = fl_clamp(sub01   + lfo * 0.5f, 0.0f, 1.0f); break;
            case LD_OSC_PITCH: {
                float sgn = lfo >= 0.0f ? 1.0f : -1.0f;
                tune_mod = sgn * fl_lfo_pitch_depth_st(fm_fabsf(lfo));
                break;
            }
            default: break;
            }
        }
        /* Keep live AMP/FLT envelopes responsive to live knob turns & LFO modulation */
        r->env_amp_mul = env_decay_mul_from_u8(dec01);
        if (c->lfo_dest == LD_ENV_ATK && r->env_stage == 1u) {
            float atk_s = 0.002f + atk01 * atk01 * 1.40f;
            r->env_atk_rate = 1.0f / (atk_s * 44100.0f);
        }
        if (c->lfo_dest == LD_FLT_DEC) {
            float fd_s = 0.015f + fdec01 * fdec01 * 2.00f;
            float tau8 = (fd_s * (1.0f / 4.0f)) * (44100.0f / 8.0f);
            if (tau8 < 2.0f) tau8 = 2.0f;
            r->env_flt_mul = 1.0f - (1.0f / tau8);
        }

        /* Crescent exponential portamento (5ms..1.50s, tau = t * 0.35), stepped at 24/32-sample resolution */
        int gliding = 0;
        float gld_tau = 0.0f;
        if (r->has_pitch) {
            float diff = r->pitch_target - r->pitch_cur;
            if (fm_fabsf(diff) > 0.005f) {
                float t_s = fl_glide_time_s((uint8_t)(gld01 * 100.0f + 0.5f));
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
            if (sv->mode != SMODE_PLAY) {
                uint8_t sm = c->smpl_mode < N_SMODE ? c->smpl_mode : SMODE_PLAY;
                if (sm == SMODE_PLAY) sm = sv->mode;
                if (gliding) {
                    float dt = (float)n * (1.0f / 44100.0f);
                    r->pitch_cur += (r->pitch_target - r->pitch_cur) * (dt / (gld_tau + dt));
                    r->note_f = r->pitch_cur;
                    eff_note = fl_clamp(r->note_f + tune_mod, 12.0f, 116.0f);
                }
                sample_voice_set_gran(sv, sm, k0, k1, k2, k3, eff_note);
                sample_voice_render_granular(sv, v_tmp, n);
            } else if (gliding) {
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
            dryad_set_params(dr, k0, k1, k2, k3, 0.25f, sub01);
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
            tryad_set_params(tr, k0, k1, k2, k3, 0.25f, sub01);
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
            float flt_env_amt = (fenv01 - 0.5f) * 1.6f;
            float keytrk_off  = keyt01 * ((r->note_f - 60.0f) * (1.0f / 48.0f));
            int has_fenv = (flt_env_amt > 0.01f || flt_env_amt < -0.01f);
            int flt_bypass = (c->flt_type == FLT_LP24 || c->flt_type == FLT_LP12) &&
                             cut01 > 0.96f && res01 < 0.05f && !has_fenv && keyt01 < 0.005f;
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
        int self_enveloped = mch_is_lxr(r->cur_mch) || (r->cur_mch == MCH_SAMPLE && c->smpl_mode == SMODE_PLAY) ||
                             r->cur_mch == MCH_PL_BD || r->cur_mch == MCH_PL_SD ||
                             r->cur_mch == MCH_PL_HH;
        uint8_t emode = c->env_mode;
        uint8_t use_nl = r->use_note_len;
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
            if (n > 0u) {
                float y_end = v_tmp[n - 1u];
                r->last_l = fl_finite(y_end * pan_l);
                r->last_r = fl_finite(y_end * pan_r);
            }
            pk *= lvl01;
        } else {
            r->last_l = 0.0f;
            r->last_r = 0.0f;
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

int voice_sample_gran_viz(int trk, float *scan_u, float g_u[SAMPLE_MAX_GRAINS],
                          float g_env[SAMPLE_MAX_GRAINS], uint8_t g_rev[SAMPLE_MAX_GRAINS])
{
    int n_out = 0;
    uint32_t i;
    if (scan_u) *scan_u = -1.0f;
    if (trk < 0 || trk >= N_TRACKS) return 0;
    trk_rt_t *r = &trk_rt[trk];
    if (r->cur_mch != MCH_SAMPLE || !r->eng || !r->sounding || g_sgran.len < 16u) return 0;
    const sample_voice_t *sv = (const sample_voice_t *)r->eng;
    if (!sv->active || sv->mode == SMODE_PLAY) return 0;
    float inv_nf = 1.0f / (float)g_sgran.len;
    if (scan_u) *scan_u = fl_clamp(sv->scan_pos * inv_nf, 0.0f, 1.0f);
    for (i = 0u; i < SAMPLE_MAX_GRAINS; i++) {
        const sample_grain_t *g = &sv->grains[i];
        float ph, env;
        if (!g->active) continue;
        ph = g->phase;
        if (g->perc) {
            env = ph < 0.04f ? (ph * 25.0f) : ((1.0f - ph) * (1.0f - ph));
        } else {
            float om = 1.0f - ph;
            env = 16.0f * ph * ph * om * om;
        }
        g_u[n_out] = fl_clamp(g->pos * inv_nf, 0.0f, 1.0f);
        g_env[n_out] = fl_clamp(env, 0.0f, 1.0f);
        g_rev[n_out] = (g->step < 0.0f) ? 1u : 0u;
        n_out++;
    }
    return n_out;
}
