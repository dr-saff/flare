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
void fx_note_seed(float note_f);
const void *fx_sap_state_ptr(void);
const void *fx_cloudy_buf_ptr(void);
const fx_bd_grain_t *fx_beads_grains_ptr(int *out_count, int *out_last);

/* Exact Crescent FX parameter unit/label helpers (shared by fx.c DSP and app.c UI) */
#define FX_BEADS_DELAY_K 0.97f
int         fx_hybrid_is_sync(float k1);
const char *fx_hybrid_sync_name(float k1);
float       fx_hybrid_time_s(float k1, float bpm, float min_s, float max_s);
float       fx_beads_max_s(uint8_t qual);
float       fx_beads_size_s(float k2, int *is_rev);
float       fx_cloud_size_s(float k2);
float       fx_td_drive(float k3);
int         fx_density_is_note(float k3);
float       fx_density_hz(float k3);

/* Core 2 block processor: Send Bus A + Send Bus B + Analog Drive + Sidechain Comp -> stereo out */
void fx_process_block(const fx_cfg_t *cfg, uint16_t tempo_bpm,
                      const float *dry_l, const float *dry_r,
                      const float *send_a_l, const float *send_a_r,
                      const float *send_b_l, const float *send_b_r,
                      const float *sc_mono,
                      float *out_l, float *out_r, uint32_t n);
