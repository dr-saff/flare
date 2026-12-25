/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
/* 44.1 kHz 4-bit IMA-ADPCM sample bank reader reading directly from plat_res() Flash (0 B SRAM copy). */
#pragma once
#include <stdint.h>
#include "plat.h"
#include "fastmath.h"

#define FLSB_MAGIC 0x42534C46u /* "FLSB" */

typedef struct {
    char     name[12];
    uint32_t offset;
    uint32_t nframes;
    uint32_t nbytes;
} flsb_entry_t;

typedef struct {
    const uint8_t *base;
    uint32_t       len;
    uint32_t       count;
    const flsb_entry_t *entries;
} sample_bank_t;

#define SAMPLE_MAX_GRAINS 4u
#define SAMPLE_GRAN_MAX   8192u /* 16 KiB shared SRAM PCM cache for random-access granular playback */

typedef struct {
    float   pos;     /* fractional position in g_sgran.pcm */
    float   step;    /* playback increment per 44.1 kHz sample (negative = reverse) */
    float   phase;   /* 0..1 normalized grain life */
    float   inv_len; /* 1 / grain_length_samples */
    uint8_t active;
    uint8_t perc;    /* 1 = HIT percussive impact envelope, 0 = C1 Hann bell */
    uint8_t pad_[2];
} sample_grain_t;

typedef struct {
    uint8_t  slot;
    uint8_t  decim;
    uint16_t pad_;
    uint32_t len;
    int16_t  pcm[SAMPLE_GRAN_MAX];
} sample_gran_cache_t;

extern sample_gran_cache_t g_sgran;

typedef struct {
    uint8_t  slot;
    uint8_t  active;
    uint8_t  mode;      /* 0=PLAY, 1=SCAN, 2=CLOUD, 3=HIT */
    int8_t   idx;
    int16_t  pred;
    uint16_t pad_;
    uint32_t dec_pos;   /* next ADPCM sample index to decode */
    float    phase;     /* fractional playback position */
    float    rate;      /* playback increment per 44.1 kHz sample */
    float    s0, s1;    /* last two decoded samples for linear interpolation */
    float    env;       /* decay envelope */
    float    env_mul;
    float    shim_lp;   /* 1-pole LP for high-shelf shimmer boost */
    float    shim_amt;
    float    vel;
    uint32_t nframes;
    const uint8_t *data;
    /* Granular state (Crescent 1161fc9 parity: SCAN / CLOUD / HIT) */
    float    g_k[4];
    float    g_pitch;
    float    scan_pos;
    float    spawn_acc;
    uint32_t rng;
    sample_grain_t grains[SAMPLE_MAX_GRAINS];
} sample_voice_t;

/* 194 B in RAM (.data) so ADPCM decoding never hits SPI Flash for step/index LUTs */
static int16_t kImaStep[89] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,
    130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,
    1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,
    5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,
    27086,29794,32767
};
static int8_t kImaIdx[16] = { -1,-1,-1,-1,2,4,6,8,-1,-1,-1,-1,2,4,6,8 };

static inline uint32_t flsb_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void sample_bank_init(sample_bank_t *b)
{
    uint32_t len = 0u;
    const uint8_t *p = plat_res(&len);
    b->base = 0; b->len = 0; b->count = 0; b->entries = 0;
    if (!p || len < 16u) return;
    if (flsb_u32(p) != FLSB_MAGIC) return;
    uint32_t cnt = flsb_u32(p + 8u);
    if (cnt == 0u || cnt > 32u || 16u + cnt * 24u > len) return;
    b->base = p;
    b->len = len;
    b->count = cnt;
    b->entries = (const flsb_entry_t *)(const void *)(p + 16u);
}

static inline const char *sample_bank_name(const sample_bank_t *b, uint32_t slot)
{
    if (!b->count) return "NO BANK";
    return b->entries[slot % b->count].name;
}

static inline __attribute__((always_inline)) float ima_step_one(sample_voice_t *sv)
{
    if (sv->dec_pos >= sv->nframes) return 0.0f;
    uint8_t byte = sv->data[sv->dec_pos >> 1];
    uint8_t nib = (sv->dec_pos & 1u) ? (byte >> 4) : (byte & 0x0Fu);
    sv->dec_pos++;
    int32_t step = kImaStep[sv->idx];
    int32_t diff = step >> 3;
    if (nib & 4u) diff += step;
    if (nib & 2u) diff += step >> 1;
    if (nib & 1u) diff += step >> 2;
    int32_t pred = (int32_t)sv->pred + ((nib & 8u) ? -diff : diff);
    if (pred > 32767) pred = 32767;
    else if (pred < -32768) pred = -32768;
    sv->pred = (int16_t)pred;
    int32_t ni = (int32_t)sv->idx + (int32_t)kImaIdx[nib];
    if (ni < 0) ni = 0;
    else if (ni > 88) ni = 88;
    sv->idx = (int8_t)ni;
    return (float)pred * (1.0f / 32768.0f);
}

static inline void sample_voice_trigger(sample_voice_t *sv, const sample_bank_t *b,
                                        uint8_t slot, float note_st, float start01,
                                        float decay01, float shim01, float vel)
{
    if (!b->count) { sv->active = 0; return; }
    uint32_t s = slot % b->count;
    const flsb_entry_t *e = &b->entries[s];
    if (e->offset + e->nbytes > b->len) { sv->active = 0; return; }
    sv->slot = (uint8_t)s;
    sv->data = b->base + e->offset;
    sv->nframes = e->nframes;
    sv->pred = 0;
    sv->idx = 0;
    sv->dec_pos = 0;
    sv->vel = vel;
    sv->rate = fm_exp2f((note_st - 60.0f) * (1.0f / 12.0f));
    if (sv->rate < 0.25f) sv->rate = 0.25f;
    if (sv->rate > 4.0f)  sv->rate = 4.0f;
    /* Fast-forward ADPCM state for transient start trimming (capped at 4096 samples = ~93 ms to keep ISR bounded) */
    uint32_t max_skip = e->nframes > 16u ? (e->nframes - 16u) : 0u;
    if (max_skip > 4096u) max_skip = 4096u;
    uint32_t skip = (uint32_t)(start01 * (float)max_skip);
    while (sv->dec_pos < skip) (void)ima_step_one(sv);
    sv->s0 = ima_step_one(sv);
    sv->s1 = ima_step_one(sv);
    sv->phase = 0.0f;
    sv->env = 1.0f;
    /* Decay 0..1 -> 25 ms .. full sample length (1.0 = natural tail) */
    if (decay01 >= 0.96f) {
        sv->env_mul = 1.0f;
    } else {
        float tau_s = 0.025f + decay01 * decay01 * 1.85f;
        sv->env_mul = 1.0f - (1.0f / (tau_s * 44100.0f));
    }
    sv->shim_lp = 0.0f;
    sv->shim_amt = (shim01 - 0.5f) * 1.4f; /* <0.5 darkens, >0.5 adds silky air shelf */
    sv->active = 1;
}

static inline float sample_voice_step(sample_voice_t *sv)
{
    if (!sv->active) return 0.0f;
    float y = sv->s0 + (sv->s1 - sv->s0) * sv->phase;
    sv->phase += sv->rate;
    while (sv->phase >= 1.0f) {
        sv->phase -= 1.0f;
        sv->s0 = sv->s1;
        if (sv->dec_pos < sv->nframes) {
            sv->s1 = ima_step_one(sv);
        } else {
            sv->s1 = 0.0f;
            sv->active = 0;
            break;
        }
    }
    sv->shim_lp += 0.56f * (y - sv->shim_lp);
    y += (y - sv->shim_lp) * sv->shim_amt;
    y *= sv->env * sv->vel;
    sv->env *= sv->env_mul;
    if (sv->env < 0.0005f) sv->active = 0;
    return y;
}

static PLAT_RAM_CODE __attribute__((noinline)) void sample_voice_render(sample_voice_t *__restrict sv, float *__restrict out, uint32_t n)
{
    uint32_t i;
    if (!sv->active) {
        for (i = 0; i < n; i++) out[i] = 0.0f;
        return;
    }
    float env = sv->env, mul = sv->env_mul, vel = sv->vel;
    float slp = sv->shim_lp, samt = sv->shim_amt;
    int do_shim = (samt > 0.03f || samt < -0.03f);
    /* Fast unity-pitch path (no fractional interpolation / phase loop!) */
    if (sv->rate > 0.999f && sv->rate < 1.001f) {
        for (i = 0; i < n; i++) {
            float y = sv->s0;
            sv->s0 = sv->s1;
            if (sv->dec_pos < sv->nframes) {
                sv->s1 = ima_step_one(sv);
            } else {
                sv->s1 = 0.0f;
                sv->active = 0;
                for (; i < n; i++) out[i] = 0.0f;
                break;
            }
            if (do_shim) {
                slp += 0.56f * (y - slp);
                y += (y - slp) * samt;
            }
            out[i] = y * env * vel;
            env *= mul;
        }
    } else {
        float ph = sv->phase, rt = sv->rate;
        for (i = 0; i < n; i++) {
            float y = sv->s0 + (sv->s1 - sv->s0) * ph;
            ph += rt;
            while (ph >= 1.0f) {
                ph -= 1.0f;
                sv->s0 = sv->s1;
                if (sv->dec_pos < sv->nframes) {
                    sv->s1 = ima_step_one(sv);
                } else {
                    sv->s1 = 0.0f;
                    sv->active = 0;
                    break;
                }
            }
            if (do_shim) {
                slp += 0.56f * (y - slp);
                y += (y - slp) * samt;
            }
            out[i] = y * env * vel;
            env *= mul;
            if (!sv->active) {
                for (i++; i < n; i++) out[i] = 0.0f;
                break;
            }
        }
        sv->phase = ph;
    }
    sv->shim_lp = slp;
    sv->env = env;
    if (env < 0.0005f) sv->active = 0;
}

/* ---------------- Granular Sampler Engine (Crescent 1161fc9 parity: SCAN / CLOUD / HIT) ---------------- */
static inline void sample_gran_prepare(const sample_bank_t *b, uint8_t slot)
{
    uint32_t s, decim, n_out, i, j, pos = 0u;
    int32_t pred = 0, idx = 0;
    const flsb_entry_t *e;
    const uint8_t *src;
    if (!b || !b->count) return;
    s = slot % b->count;
    if (g_sgran.len > 0u && g_sgran.slot == (uint8_t)s) return;
    e = &b->entries[s];
    if (e->offset + e->nbytes > b->len || e->nframes < 16u) return;
    src = b->base + e->offset;
    decim = (e->nframes + SAMPLE_GRAN_MAX - 1u) / SAMPLE_GRAN_MAX;
    if (decim < 1u) decim = 1u;
    if (decim > 16u) decim = 16u;
    n_out = e->nframes / decim;
    if (n_out > SAMPLE_GRAN_MAX) n_out = SAMPLE_GRAN_MAX;
    if (n_out < 16u) return;
    for (i = 0u; i < n_out; i++) {
        int32_t acc = 0;
        for (j = 0u; j < decim; j++) {
            if (pos < e->nframes) {
                uint8_t byte = src[pos >> 1];
                uint8_t nib = (pos & 1u) ? (byte >> 4) : (byte & 0x0Fu);
                int32_t step = kImaStep[idx];
                int32_t diff = step >> 3;
                if (nib & 4u) diff += step;
                if (nib & 2u) diff += step >> 1;
                if (nib & 1u) diff += step >> 2;
                pred += (nib & 8u) ? -diff : diff;
                if (pred > 32767) pred = 32767;
                else if (pred < -32768) pred = -32768;
                idx += (int32_t)kImaIdx[nib];
                if (idx < 0) idx = 0;
                else if (idx > 88) idx = 88;
                pos++;
            }
            acc += pred;
        }
        g_sgran.pcm[i] = (int16_t)(acc / (int32_t)decim);
    }
    g_sgran.slot = (uint8_t)s;
    g_sgran.decim = (uint8_t)decim;
    g_sgran.len = n_out;
}

static inline float sample_gran_rng_f(sample_voice_t *sv)
{
    uint32_t x = sv->rng;
    if (x == 0u) x = 0x5A17C3E1u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    sv->rng = x;
    return (float)(x & 0xFFFFu) * (1.0f / 65536.0f);
}

static __attribute__((noinline)) void sample_gran_spawn(sample_voice_t *sv)
{
    uint32_t i, slot = 0u;
    float max_ph = -1.0f;
    float nf, len_ms, len_samp, gpos, gstep, r1, r2, r3;
    sample_grain_t *g;
    if (g_sgran.len < 16u) return;
    for (i = 0u; i < SAMPLE_MAX_GRAINS; i++) {
        if (!sv->grains[i].active) { slot = i; break; }
        if (sv->grains[i].phase > max_ph) { max_ph = sv->grains[i].phase; slot = i; }
    }
    g = &sv->grains[slot];
    nf = (float)g_sgran.len;
    r1 = sample_gran_rng_f(sv);
    r2 = sample_gran_rng_f(sv);
    r3 = sample_gran_rng_f(sv);

    gstep = sv->g_pitch / (float)(g_sgran.decim ? g_sgran.decim : 1u);
    if (sv->mode == 1u) { /* SMODE_SCAN */
        len_ms = 14.0f + sv->g_k[1] * sv->g_k[1] * 206.0f;
        gpos = sv->scan_pos + (r1 - 0.5f) * 2.0f * sv->g_k[3] * 0.25f * nf;
        if (sv->g_k[3] > 0.35f && r2 < (sv->g_k[3] - 0.35f) * 0.70f) gstep = -gstep;
        g->perc = 0u;
    } else if (sv->mode == 2u) { /* SMODE_CLOUD */
        len_ms = 16.0f + sv->g_k[1] * sv->g_k[1] * 204.0f;
        gpos = sv->g_k[0] * (nf - 2.0f) + (r1 + r2 - 1.0f) * sv->g_k[3] * 0.45f * nf;
        gstep *= 1.0f + (r3 - 0.5f) * 0.022f * sv->g_k[3];
        if (sv->g_k[3] > 0.65f) {
            float sh = (sv->g_k[3] - 0.65f) * (1.0f / 0.35f);
            float r4 = sample_gran_rng_f(sv);
            if (r4 < sh * 0.25f) gstep *= 2.0f;
            else if (r4 < sh * 0.50f) gstep = -gstep;
        }
        g->perc = 0u;
    } else { /* SMODE_HIT */
        len_ms = 8.0f + sv->g_k[1] * sv->g_k[1] * 132.0f;
        gpos = sv->g_k[0] * (nf - 2.0f) + (r1 - 0.5f) * 2.0f * sv->g_k[3] * 0.50f * nf;
        gstep *= 1.0f + (r2 - 0.5f) * 0.14f * sv->g_k[3];
        g->perc = 1u;
    }
    while (gpos < 0.0f) gpos += (nf - 1.0f);
    while (gpos >= nf - 1.0f) gpos -= (nf - 1.0f);
    len_samp = len_ms * 44.1f;
    if (len_samp < 64.0f) len_samp = 64.0f;
    g->pos = gpos;
    g->step = gstep;
    g->phase = 0.0f;
    g->inv_len = 1.0f / len_samp;
    g->active = 1u;
}

static inline void sample_voice_set_gran(sample_voice_t *sv, uint8_t mode,
                                         float k0, float k1, float k2, float k3, float note_st)
{
    sv->mode = mode;
    sv->g_k[0] = k0; sv->g_k[1] = k1; sv->g_k[2] = k2; sv->g_k[3] = k3;
    sv->g_pitch = fm_clampf(fm_exp2f((note_st - 60.0f) * (1.0f / 12.0f)), 0.125f, 4.0f);
}

static inline void sample_voice_trigger_ex(sample_voice_t *sv, const sample_bank_t *b,
                                           uint8_t slot, uint8_t mode, float note_st,
                                           float k0, float k1, float k2, float k3, float vel)
{
    uint32_t i;
    if (mode == 0u) {
        sv->mode = 0u;
        sample_voice_trigger(sv, b, slot, note_st, k1, k2, k3, vel);
        return;
    }
    if (!b || !b->count) { sv->active = 0u; return; }
    sample_gran_prepare(b, slot);
    if (g_sgran.len < 16u) { sv->active = 0u; return; }
    sv->slot = (uint8_t)(slot % b->count);
    sv->vel = vel;
    sample_voice_set_gran(sv, mode, k0, k1, k2, k3, note_st);
    sv->scan_pos = (mode == 1u && k0 < 0.48f) ? (float)(g_sgran.len - 2u) : 0.0f;
    sv->spawn_acc = 0.0f;
    sv->rng ^= (uint32_t)((int32_t)note_st * 2654435761u) ^ 0x9E3779B9u;
    for (i = 0u; i < SAMPLE_MAX_GRAINS; i++) sv->grains[i].active = 0u;
    sv->active = 1u;
    sample_gran_spawn(sv);
    if (mode == 3u && k2 < 0.03f) {
        sv->spawn_acc = 1e9f;
    } else {
        float rate = (mode == 3u) ? (1.5f + k2 * k2 * 30.5f) : (3.0f + k2 * k2 * 33.0f);
        sv->spawn_acc = 44100.0f / rate;
    }
}

static __attribute__((noinline)) void sample_voice_render_granular(sample_voice_t *__restrict sv,
                                                                   float *__restrict out, uint32_t n)
{
    static const float NORM[SAMPLE_MAX_GRAINS + 1u] = { 1.0f, 1.0f, 0.72f, 0.59f, 0.51f };
    uint32_t s_i, i;
    if (!sv->active || g_sgran.len < 16u) {
        for (s_i = 0u; s_i < n; s_i++) out[s_i] = 0.0f;
        return;
    }
    uint32_t nf_u = g_sgran.len;
    float nf = (float)nf_u;
    float inv_decim = 1.0f / (float)(g_sgran.decim ? g_sgran.decim : 1u);
    const int16_t *pcm = g_sgran.pcm;
    float vel = sv->vel * (2.0f / 32768.0f);

    for (s_i = 0u; s_i < n; s_i++) {
        float sum = 0.0f;
        uint32_t n_act = 0u;

        /* SCAN mode: advance scan cursor at bipolar SPEED (50% = freeze, 0% = -2x, 100% = +2x) */
        if (sv->mode == 1u) {
            float sp = (sv->g_k[0] - 0.5f) * 2.0f;
            if (sp > -0.04f && sp < 0.04f) sp = 0.0f;
            else sp = (sp > 0.0f ? (sp - 0.04f) : (sp + 0.04f)) * (2.0f / 0.96f);
            sv->scan_pos += sp * inv_decim;
            if (sv->scan_pos < 0.0f) sv->scan_pos += (nf - 1.0f);
            else if (sv->scan_pos >= nf - 1.0f) sv->scan_pos -= (nf - 1.0f);
        }

        sv->spawn_acc -= 1.0f;
        if (sv->spawn_acc <= 0.0f) {
            if (sv->mode == 3u && sv->g_k[2] < 0.03f) {
                sv->spawn_acc = 1e9f;
            } else {
                float rate = (sv->mode == 3u)
                           ? (1.5f + sv->g_k[2] * sv->g_k[2] * 30.5f)
                           : (3.0f + sv->g_k[2] * sv->g_k[2] * 33.0f);
                float period = 44100.0f / rate;
                if (sv->mode == 2u)
                    period *= 0.80f + 0.40f * sample_gran_rng_f(sv);
                else if (sv->mode == 3u && sv->g_k[3] > 0.1f)
                    period *= 1.0f + (sample_gran_rng_f(sv) - 0.5f) * 0.35f * sv->g_k[3];
                sample_gran_spawn(sv);
                sv->spawn_acc = period > 64.0f ? period : 64.0f;
            }
        }

        for (i = 0u; i < SAMPLE_MAX_GRAINS; i++) {
            sample_grain_t *g = &sv->grains[i];
            float ph, w, pos, frac;
            int32_t i0, i1;
            if (!g->active) continue;
            ph = g->phase;
            if (g->perc) {
                if (ph < 0.04f) w = ph * 25.0f;
                else { float d = 1.0f - (ph - 0.04f) * (1.0f / 0.96f); w = d * d * d; }
            } else {
                float om = 1.0f - ph;
                w = 16.0f * ph * ph * om * om; /* C1 Hann-like bell, peak 1.0, 0 trig calls */
            }
            pos = g->pos;
            i0 = (int32_t)pos;
            if (i0 < 0) i0 = 0;
            else if ((uint32_t)i0 >= nf_u) i0 = (int32_t)(nf_u - 1u);
            i1 = ((uint32_t)i0 + 1u < nf_u) ? (i0 + 1) : 0;
            frac = pos - (float)i0;
            sum += ((float)pcm[i0] + ((float)pcm[i1] - (float)pcm[i0]) * frac) * w;
            n_act++;

            pos += g->step;
            if (pos < 0.0f) pos += (nf - 1.0f);
            else if (pos >= nf - 1.0f) pos -= (nf - 1.0f);
            g->pos = pos;
            ph += g->inv_len;
            if (ph >= 1.0f) g->active = 0u;
            else g->phase = ph;
        }
        out[s_i] = sum * NORM[n_act] * vel;
    }
}
