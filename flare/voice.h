/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#pragma once
#include <stdint.h>
#include "state.h"
#include "sample_bank.h"

/* Per-track runtime telemetry for UI (read by app.c) */
typedef struct {
    float peak[N_TRACKS];       /* live post-fader peak 0..1 */
    float wave[64];             /* selected track live oscilloscope snapshot */
    uint8_t active_mask;        /* bitmask of tracks currently sounding */
    uint8_t arena_used_kb;      /* shared engine arena usage in KB */
    uint8_t arena_total_kb;
} voice_viz_t;

extern sample_bank_t g_sbank;
extern voice_viz_t   g_vviz;

void voice_init(void);
void voice_sync_kit(const pattern_t *pat);
void voice_trigger(int trk, const pattern_t *pat, float note_st, float vel01, int step_idx);
void voice_note_off(int trk);
void voice_panic(void);

/* Renders n frames (<= 256) of all 8 tracks on Core 1 into dry L/R, Send A L/R, Send B L/R, and Sidechain mono tap. */
void voice_render_block(const pattern_t *pat, int sel_trk,
                        float *dry_l, float *dry_r,
                        float *send_a_l, float *send_a_r,
                        float *send_b_l, float *send_b_r,
                        float *sc_mono, uint32_t n);
