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

typedef struct {
    uint8_t  slot;
    uint8_t  active;
    int16_t  pred;
    int8_t   idx;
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
