/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#pragma once
#include <stdint.h>
#include "state.h"

typedef struct {
    float gr_db;          /* live Master Sidechain Comp gain reduction (0 .. -24 dB) */
    float gr_norm;        /* 0..1 normalized GR for vertical meter */
    float mst_in_peak;    /* live master drive operating dot */
    float fx1_env;        /* Send A activity 0..1 */
    float fx1_env_in;     /* Send A input activity 0..1 */
    float fx2_env;        /* Send B activity 0..1 */
    float fx2_env_in;     /* Send B input activity 0..1 */
    float fx1_phase;      /* animation phase for Beady/Tape/Cloudy */
} fx_viz_t;

typedef struct {
    float pos, inc, age, len, inv_len, pan;
} fx_bd_grain_t;

extern fx_viz_t g_fviz;

void fx_init(void);
void fx_reset(void);
const void *fx_sap_state_ptr(void);
const void *fx_cloudy_buf_ptr(void);
const fx_bd_grain_t *fx_beads_grains_ptr(int *out_count, int *out_last);

/* Core 2 block processor: Send Bus A + Send Bus B + 2x Oversampled Analog Drive + Sidechain Comp -> stereo out */
void fx_process_block(const fx_cfg_t *cfg, uint16_t tempo_bpm,
                      const float *dry_l, const float *dry_r,
                      const float *send_a_l, const float *send_a_r,
                      const float *send_b_l, const float *send_b_r,
                      const float *sc_mono,
                      float *out_l, float *out_r, uint32_t n);
