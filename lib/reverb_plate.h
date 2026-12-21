/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* A plate reverb in the Dattorro topology (J. Dattorro, "Effect Design Part 1: Reverberator and Other Filters",
 * J. Audio Eng. Soc., 1997, a published, widely implemented structure, not anyone's proprietary code): a mono
 * input diffuser (four allpass stages) feeds two cross-coupled "tank" loops, each an allpass, a delay, a
 * one-pole damping low-pass and a decay gain, the tail of one tank feeding the head of the other; the stereo
 * output taps each tank's delay line. Original implementation; delay lengths here are sized down for a small,
 * RAM-constrained device rather than taken from the paper (REVERB_PLATE_* below are the knobs to retune them).
 * This stands in for a closer port of Mutable Instruments Clouds' reverb (third_party/vendor/mutable-instruments/
 * clouds/dsp/fx/reverb.h, MIT) -- a candidate for later, not done here: see docs/ALPHA.md. */
#pragma once
#include <stdint.h>
#include "fastmath.h"

#define REVERB_PLATE_DIFFUSER_LEN 384
#define REVERB_PLATE_TANK_AP_LEN 1536
#define REVERB_PLATE_TANK_DELAY_LEN 4608

typedef struct {
    float diffuser_coef[4];
    float diffuser_buf[4][REVERB_PLATE_DIFFUSER_LEN];
    uint16_t diffuser_pos[4];
    uint16_t diffuser_len[4];

    float tank_ap_buf[2][REVERB_PLATE_TANK_AP_LEN];
    uint16_t tank_ap_pos[2];
    uint16_t tank_ap_len[2];
    float tank_delay_buf[2][REVERB_PLATE_TANK_DELAY_LEN];
    uint16_t tank_delay_pos[2];
    uint16_t tank_delay_len[2];
    float damping_lp[2];

    float decay;      /* 0..1 */
    float damping;     /* 0..1 */
} reverb_plate_t;

static inline void reverb_plate_init(reverb_plate_t *r)
{
    int i;
    for (i = 0; i < 4; i++) {
        r->diffuser_coef[i] = 0.7f;
        r->diffuser_pos[i] = 0;
    }
    r->diffuser_len[0] = 142; r->diffuser_len[1] = 107; r->diffuser_len[2] = 379; r->diffuser_len[3] = 277;
    for (i = 0; i < 4; i++)
        for (int j = 0; j < REVERB_PLATE_DIFFUSER_LEN; j++) r->diffuser_buf[i][j] = 0.0f;

    r->tank_ap_len[0] = 672; r->tank_ap_len[1] = 908;
    r->tank_delay_len[0] = 4453; r->tank_delay_len[1] = 3720;
    for (i = 0; i < 2; i++) {
        r->tank_ap_pos[i] = r->tank_delay_pos[i] = 0;
        r->damping_lp[i] = 0.0f;
        for (int j = 0; j < REVERB_PLATE_TANK_AP_LEN; j++) r->tank_ap_buf[i][j] = 0.0f;
        for (int j = 0; j < REVERB_PLATE_TANK_DELAY_LEN; j++) r->tank_delay_buf[i][j] = 0.0f;
    }
    r->decay = 0.5f;
    r->damping = 0.5f;
}

static inline void reverb_plate_set_decay(reverb_plate_t *r, float decay01) { r->decay = fm_clampf(decay01, 0.0f, 0.97f); }
static inline void reverb_plate_set_damping(reverb_plate_t *r, float damping01) { r->damping = fm_clampf(damping01, 0.0f, 1.0f); }

/* A fixed-length allpass delay: coef around 0.6-0.7 for diffusion. */
static inline float reverb_plate__allpass(float *buf, uint16_t *pos, uint16_t len, float coef, float in)
{
    float delayed = buf[*pos];
    float w = in + coef * delayed;
    float out = delayed - coef * w;
    buf[*pos] = w;
    *pos = (uint16_t)((*pos + 1) % len);
    return out;
}

static inline float reverb_plate__delay(float *buf, uint16_t *pos, uint16_t len, float in)
{
    float out = buf[*pos];
    buf[*pos] = in;
    *pos = (uint16_t)((*pos + 1) % len);
    return out;
}

/* One sample: mono in, stereo wet out (caller mixes with dry and applies an overall level). */
static inline void reverb_plate_process(reverb_plate_t *r, float in, float *out_l, float *out_r)
{
    int i;
    float x = in * 0.5f;
    float tank_in[2], tank_out[2];

    for (i = 0; i < 4; i++)
        x = reverb_plate__allpass(r->diffuser_buf[i], &r->diffuser_pos[i], r->diffuser_len[i],
                                   r->diffuser_coef[i], x);

    /* cross-feed: each tank's delayed output (read before this sample's write) feeds the other tank's input */
    tank_in[0] = x + r->tank_delay_buf[1][r->tank_delay_pos[1]] * r->decay;
    tank_in[1] = x + r->tank_delay_buf[0][r->tank_delay_pos[0]] * r->decay;

    for (i = 0; i < 2; i++) {
        float y = reverb_plate__allpass(r->tank_ap_buf[i], &r->tank_ap_pos[i], r->tank_ap_len[i], 0.6f, tank_in[i]);
        r->damping_lp[i] += (y - r->damping_lp[i]) * (1.0f - r->damping * 0.6f);
        tank_out[i] = reverb_plate__delay(r->tank_delay_buf[i], &r->tank_delay_pos[i], r->tank_delay_len[i],
                                            fm_flush(r->damping_lp[i]));
    }
    *out_l = tank_out[0];
    *out_r = tank_out[1];
}
