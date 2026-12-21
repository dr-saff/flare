/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* Marbles-inspired mono generative sequencer/arpeggiator: two 16-step Deja Vu random sequences (gates and notes),
 * metric-locked multi-resolution cluster gates (sparse coarse grid -> syncopated groove -> dense fine bursts), and
 * a closed-form Beta-like Spread/Bias pitch shaper quantized strictly to the held keyboard notes across up to +-2
 * octaves. Technique informed by reading third_party/vendor/mutable-instruments/marbles/random/{random_sequence,
 * distributions}.h, reimplemented cleanly in freestanding C99 with zero lookup tables. */
#pragma once
#include <stdint.h>
#include "fastmath.h"

#define MARBLES_MAX_LEN 64

/* Locked center virtual notch on DEJA VU (0..1): 46%..54% locks both sequences completely. Half a 2% detent of
 * margin each side: 0.5 - 2 * 0.02 rounds to 0.45999998 in float, which left the notch one detent below the
 * centre against two above. */
#define MARBLES_LOCK_LO 0.455f
#define MARBLES_LOCK_HI 0.545f

typedef struct {
    uint16_t loop[MARBLES_MAX_LEN]; /* uniform draws in [0, 1) as Q16 (saves 128 B per instance) */
    uint8_t write_head;          /* circular write index into loop[] */
    uint8_t step;                /* playback index in 0..length-1 */
    uint8_t length;              /* active loop length, 1..64 */
    uint32_t written;            /* values written since init: where each one sits on screen (marbles_rseq_cell) */
} marbles_rseq_t;

typedef struct {
    marbles_rseq_t gate_seq;     /* stepped once per base 1/8-note step */
    marbles_rseq_t note_seq;     /* stepped once per fired gate/sub-pulse (polymetric) */
    uint8_t length;              /* SELECT: 1..64 gate loop length */
    uint8_t note_len;            /* ALGORITHM (KA): 0 = SYNC (reset notes with gates at beat 0), 1..64 = independent note loop length */
    float gates;                 /* K1: 0..1 coarse/sparse -> fine/dense clusters */
    float deja_vu;               /* K2: 0..1 mutate <- 0.5 LOCK -> shuffle */
    float spread;                /* K3: 0..1 collapsed -> bell -> uniform -> bimodal */
    float bias;                  /* K4: 0..1 -2 oct <- center -> +2 oct */
    uint32_t rng;                /* xorshift32 state, must be nonzero */

    uint8_t beat;                /* metric position 0..length-1: +1 every base step, whatever DEJA VU does to
                                  * gate_seq's playback index (a mutation resets that index to length-1, a shuffle
                                  * jumps it; feeding it to the metric tiers parked DEJA VU 0% on one offbeat) */
    uint8_t cur_subdiv;          /* 0..4 triggers scheduled in the current base step */
    uint8_t cur_sub_idx;         /* next sub-pulse index to fire (0..cur_subdiv) */
    float gate_samples_left;     /* remaining samples before note-off of the active mono note */
    uint8_t viz_g[MARBLES_MAX_LEN];  /* per-beat gate uniform (0..255) last played there: what the screen's rhythm shows */
    uint8_t last_fire_step;      /* gate step index of most recently fired marble (0..15, 0xFF=none) */
    uint8_t last_fire_sub;       /* sub-pulse index of most recently fired marble (0..3) */
    uint8_t started;             /* 0 until the first step has been entered */

    /* 1-step lookahead for the spinning-wheel -> target-cup visualization (zero audio latency):
     * marbles leave the wheel's 3 o'clock launcher ahead of the beat and land right as the note plays. */
    float cur_u[4];              /* note uniforms for current beat's sub-pulses 0..cur_subdiv-1 */
    float next_g;                /* pre-rolled gate uniform for upcoming beat */
    float next_u[4];             /* pre-rolled note uniforms for upcoming beat's sub-pulses */
    uint8_t next_beat;           /* upcoming metric beat index (0..length-1) */
    uint8_t next_u_n;            /* number of pre-rolled sub-pulse note uniforms in next_u[] */
    uint8_t next_ready;          /* 1 once next_* is populated */
#define MARBLES_HIT_HIST 8u
    int8_t hit_notes[MARBLES_HIT_HIST];   /* recent fired MIDI notes for piano-roll impact highlights */
    uint32_t hit_times[MARBLES_HIT_HIST]; /* plat_ms() of each impact (0 = unused) */
    uint8_t hit_wr;                       /* circular write index into hit_notes/hit_times */
    int8_t hit_note;                      /* last fired MIDI note (-1 if none) */
} marbles_t;

static inline uint32_t marbles__xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    if (!x) x = 0x4D52424Cu; /* "MRBL" fallback */
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static inline float marbles__randf(uint32_t *rng)
{
    return (float)(marbles__xorshift32(rng) & 0xFFFFFFu) * (1.0f / 16777216.0f);
}

static inline int marbles_is_locked(float deja_vu)
{
    return deja_vu >= MARBLES_LOCK_LO && deja_vu <= MARBLES_LOCK_HI;
}

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define MB_MINSIZE __attribute__((minsize))
#endif
#endif
#ifndef MB_MINSIZE
#define MB_MINSIZE
#endif

static inline uint16_t marbles__randu16(uint32_t *rng)
{
    return (uint16_t)((marbles__xorshift32(rng) >> 8) & 0xFFFFu);
}

static inline void marbles_rseq_init(marbles_rseq_t *s, uint8_t length, uint32_t *rng)
{
    int i;
    if (length < 1) length = 1;
    if (length > MARBLES_MAX_LEN) length = MARBLES_MAX_LEN;
    for (i = 0; i < MARBLES_MAX_LEN; i++)
        s->loop[i] = marbles__randu16(rng);
    s->write_head = 0;
    s->written = 0;
    s->length = length;
    s->step = (uint8_t)(length - 1); /* first advance lands cleanly on step 0 */
}

static inline void marbles_rseq_set_length(marbles_rseq_t *s, uint8_t length)
{
    if (length < 1) length = 1;
    if (length > MARBLES_MAX_LEN) length = MARBLES_MAX_LEN;
    s->length = length;
    if (s->step >= length)
        s->step = (uint8_t)(s->step % length);
}

/* Read slot `idx` (0 = oldest, length-1 = newest) of the active window without mutating state. */
static inline float marbles_rseq_slot(const marbles_rseq_t *s, uint8_t idx)
{
    uint32_t pos = (uint32_t)s->write_head + MARBLES_MAX_LEN - (uint32_t)s->length + (uint32_t)(idx % s->length);
    return (float)s->loop[pos % MARBLES_MAX_LEN] * (1.0f / 65536.0f);
}

/* The screen cell (0..length-1) of slot `idx`: fixed for a value as long as it is in the loop, so a mutation
 * rewrites one cell in place (the new value takes the dropped one's cell) and the read head steps (locked) or
 * jumps (shuffle) over a layout that never moves. */
static inline uint8_t marbles_rseq_cell(const marbles_rseq_t *s, uint8_t idx)
{
    return (uint8_t)((s->written + (uint32_t)idx) % (uint32_t)(s->length ? s->length : 1u));
}

/* Advance one step with Marbles' Deja Vu law:
 *   deja_vu in [LOCK_LO, LOCK_HI]: locked loop (deterministic step++)
 *   deja_vu < LOCK_LO: quadratic probability of writing a fresh random value into the loop
 *   deja_vu > LOCK_HI: quadratic probability of jumping randomly within the locked loop */
static inline MB_MINSIZE float marbles_rseq_next(marbles_rseq_t *s, float deja_vu, uint32_t *rng)
{
    float p = 0.0f;
    int mutate = 0;

    if (deja_vu < MARBLES_LOCK_LO) {
        float t = (MARBLES_LOCK_LO - deja_vu) / MARBLES_LOCK_LO;
        p = t * t;
    } else if (deja_vu > MARBLES_LOCK_HI) {
        float t = (deja_vu - MARBLES_LOCK_HI) / (1.0f - MARBLES_LOCK_HI);
        p = t * t;
    }
    if (p > 0.0f)
        mutate = marbles__randf(rng) < p;

    if (mutate && deja_vu < 0.5f) {
        s->loop[s->write_head] = marbles__randu16(rng);
        s->write_head = (uint8_t)((s->write_head + 1u) % MARBLES_MAX_LEN);
        s->written++;
        s->step = (uint8_t)(s->length - 1u);
    } else if (mutate && deja_vu > 0.5f) {
        uint8_t j = (uint8_t)(marbles__randf(rng) * (float)s->length);
        if (j >= s->length) j = (uint8_t)(s->length - 1u);
        s->step = j;
    } else {
        s->step = (uint8_t)((s->step + 1u) % s->length);
    }
    return marbles_rseq_slot(s, s->step);
}

/* Metric-locked multi-resolution Clusters gate decoder.
 * Maps a stored step uniform g in [0, 1), its step index (0..15), and K1 (`gates01` in 0..1) monotonically to
 * 0 (rest), 1 (single gate), or 2/3/4 (double/triplet/quadruplet burst within the step). */
static inline MB_MINSIZE uint8_t marbles_step_subdiv(float g, uint8_t step_pos, float gates01)
{
    float k1 = fm_clampf(gates01, 0.0f, 1.0f);
    float p, g_sub, p4, p3, p2;
    uint32_t w;

    if (step_pos == 0) {
        /* Downbeat anchor so even K1=0% stays sparsely alive rather than silent on short loops. */
        p = 0.75f + fm_clampf(k1 / 0.30f, 0.0f, 1.0f) * 0.23f;
    } else if ((step_pos & 3u) == 0u) {
        /* Tier 0: half-note downbeats (steps 4, 8, 12). */
        p = 0.38f + fm_clampf(k1 / 0.40f, 0.0f, 1.0f) * 0.59f;
    } else if ((step_pos & 1u) == 0u) {
        /* Tier 1: quarter-note beats (steps 2, 6, 10, 14). */
        p = fm_clampf((k1 - 0.12f) / 0.35f, 0.0f, 1.0f) * 0.92f;
    } else {
        /* Tier 2: eighth-note offbeats (odd steps). */
        p = fm_clampf((k1 - 0.30f) / 0.35f, 0.0f, 1.0f) * 0.92f;
    }

    if (g >= p)
        return 0;

    /* Derive a deterministic second uniform from g for subdivision selection (no extra storage). */
    w = (uint32_t)(g * 16777215.0f);
    w = (w ^ 0x9E3779B9u) * 1664525u + 1013904223u;
    g_sub = (float)(w >> 8) * (1.0f / 16777216.0f);

    p4 = fm_clampf((k1 - 0.76f) / 0.24f, 0.0f, 1.0f) * 0.50f;
    p3 = fm_clampf((k1 - 0.64f) / 0.36f, 0.0f, 1.0f) * 0.30f;
    p2 = fm_clampf((k1 - 0.46f) / 0.34f, 0.0f, 1.0f) * 0.65f;

    if (g_sub < p4) return 4;
    if (g_sub < p4 + p3) return 3;
    if (g_sub < p4 + p3 + p2) return 2;
    return 1;
}

/* Closed-form symmetric Beta-like inverse CDF (Marbles SPREAD + BIAS):
 *   spread = 0.0: collapsed to `bias`
 *   0 < spread < 0.5: unimodal bell centered at `bias`
 *   spread = 0.5: uniform (at bias=0.5) or linearly skewed toward `bias`
 *   0.5 < spread <= 1.0: bimodal U-shape pushing mass to extremes (0 with prob 1-bias, 1 with prob bias) */
static inline MB_MINSIZE float marbles_shape(float u, float spread, float bias)
{
    float s = fm_clampf(spread, 0.0f, 1.0f);
    float b_raw = fm_clampf(bias, 0.0f, 1.0f);
    float b, m, k, s_fade, t, d, y;

    if (s <= 0.0f) return b_raw;
    if (b_raw <= 0.0f) return 0.0f;
    if (b_raw >= 1.0f) return 1.0f;

    u = fm_clampf(u, 0.0f, 1.0f);
    b = fm_clampf(b_raw, 0.001f, 0.999f);
    m = 1.0f - b;
    k = fm_exp2f((0.5f - s) * 6.0f);
    /* Linearly envelope the maximum excursion by `spread` so low/medium spread stays grouped near `bias`
     * (~+-1 octave at 50%) and the full +-2 octave / vertical range is only reached as spread approaches 100%. */
    s_fade = s;

    if (u < m) {
        t = (m - u) / m;
        d = (t <= 1e-6f) ? 0.0f : fm_powf(t, k) * s_fade;
        y = b * (1.0f - d);
    } else {
        t = (u - m) / b;
        d = (t <= 1e-6f) ? 0.0f : fm_powf(t, k) * s_fade;
        y = b + (1.0f - b) * d;
    }
    return fm_clampf(y, 0.0f, 1.0f);
}

/* Builds a 128-bit MIDI bitset of the held notes expanded across -2..+2 octaves (clamped 12..115).
 * Returns total unique notes in the pool. */
static inline int marbles_pool_bits(const int8_t sorted[], int n, uint32_t bits[4])
{
    int i, oct, total = 0;
    bits[0] = bits[1] = bits[2] = bits[3] = 0u;
    if (n <= 0) return 0;
    for (oct = -2; oct <= 2; oct++) {
        for (i = 0; i < n; i++) {
            int note = (int)sorted[i] + 12 * oct;
            if (note >= 12 && note <= 115) {
                uint32_t mask = 1u << (note & 31);
                if (!(bits[note >> 5] & mask)) {
                    bits[note >> 5] |= mask;
                    total++;
                }
            }
        }
    }
    if (total == 0) {
        for (i = 0; i < n; i++) {
            int note = (int)sorted[i];
            if (note < 0) note = 0;
            if (note > 127) note = 127;
            if (!(bits[note >> 5] & (1u << (note & 31)))) {
                bits[note >> 5] |= (1u << (note & 31));
                total++;
            }
        }
    }
    return total;
}

/* Maps shaped_y in [0, 1] onto the held keyboard notes expanded by -2..-1..0..+1..+2 octaves.
 * Uses a 128-bit MIDI bitset (16 bytes of stack) to deduplicate overlapping octaves and keep strict
 * ascending pitch order without allocating a large array. */
static inline MB_MINSIZE int8_t marbles_pick_note(const int8_t sorted[], int n, float shaped_y)
{
    uint32_t bits[4];
    int total = marbles_pool_bits(sorted, n, bits), target, word, bit;

    if (total <= 0)
        return -1;

    target = (int)(fm_clampf(shaped_y, 0.0f, 1.0f) * (float)total);
    if (target >= total) target = total - 1;
    if (target < 0) target = 0;

    for (word = 0; word < 4; word++) {
        uint32_t w = bits[word];
        if (!w) continue;
        for (bit = 0; bit < 32; bit++) {
            if (w & (1u << bit)) {
                if (target == 0)
                    return (int8_t)(word * 32 + bit);
                target--;
            }
        }
    }
    return sorted[0];
}

static inline MB_MINSIZE void marbles_init(marbles_t *m, uint32_t seed)
{
    int s, sub;
    m->rng = seed ? seed : 0x4D52424Cu;
    m->length = 8;
    m->note_len = 0;    /* 0 = SYNC (notes reset with gates on beat 0); 1..64 = independent polyrhythmic note loop */
    m->gates = 0.50f;
    m->deja_vu = 0.50f; /* locked by default */
    m->spread = 0.50f;  /* medium spread (~+-1 octave) by default */
    m->bias = 0.50f;    /* centered */
    marbles_rseq_init(&m->gate_seq, m->length, &m->rng);
    marbles_rseq_init(&m->note_seq, m->length, &m->rng);
    for (s = 0; s < MARBLES_MAX_LEN; s++)
        m->viz_g[s] = (uint8_t)(marbles_rseq_slot(&m->gate_seq, (uint8_t)s) * 256.0f);
    for (s = 0; s < (int)MARBLES_HIT_HIST; s++) { m->hit_notes[s] = -1; m->hit_times[s] = 0u; }
    m->hit_wr = 0u;
    for (sub = 0; sub < 4; sub++) { m->cur_u[sub] = 0.5f; m->next_u[sub] = 0.5f; }
    m->beat = (uint8_t)(m->length - 1); /* the first base step lands on beat 0, as the sequences' own step */
    m->cur_subdiv = 0;
    m->cur_sub_idx = 0;
    m->gate_samples_left = 0.0f;
    m->last_fire_step = 0xFFu;
    m->last_fire_sub = 0;
    m->started = 0;
    m->next_g = (float)m->viz_g[0] * (1.0f / 256.0f);
    m->next_beat = 0;
    m->next_u_n = 0;
    m->next_ready = 0;
    m->hit_note = -1;
}

static inline MB_MINSIZE void marbles_set_length(marbles_t *m, uint8_t length)
{
    if (length < 1) length = 1;
    if (length > MARBLES_MAX_LEN) length = MARBLES_MAX_LEN;
    m->length = length;
    marbles_rseq_set_length(&m->gate_seq, length);
    if (m->note_len == 0u)
        marbles_rseq_set_length(&m->note_seq, length);
    if (m->beat >= length)
        m->beat = (uint8_t)(m->beat % length);
    if (m->next_ready)
        m->next_beat = (uint8_t)((m->beat + 1u) % length);
    if (m->last_fire_step != 0xFFu && m->last_fire_step >= length)
        m->last_fire_step = 0xFFu;
}

static inline void marbles_set_note_length(marbles_t *m, uint8_t note_len)
{
    if (note_len > MARBLES_MAX_LEN) note_len = MARBLES_MAX_LEN;
    m->note_len = note_len;
    marbles_rseq_set_length(&m->note_seq, note_len ? note_len : m->length);
}
