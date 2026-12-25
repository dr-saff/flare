/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#pragma once
#include <stdint.h>
#include "state.h"
#include "sample_bank.h"
#include "marbles_seq.h"

typedef struct {
    float u;
    float tonal;
    float rel;
    float lead_s;
} voice_rains_ev_t;

/* Per-track runtime telemetry for UI (read by app.c) */
typedef struct {
    float peak[N_TRACKS];       /* live post-fader peak 0..1 */
    float env_amp[N_TRACKS];    /* live amp envelope 0..1 */
    float env_flt[N_TRACKS];    /* live filter envelope 0..1 */
    float lfo_val[N_TRACKS];    /* live LFO output -1..+1 (scaled by depth) */
    float lfo_ph[N_TRACKS];     /* live LFO phase 0..1 */
    float note[N_TRACKS];       /* last triggered note (for Crescent visuals) */
    uint32_t trig_cnt[N_TRACKS];/* monotonic trigger counter per track */
    uint32_t legato_cnt[N_TRACKS];/* monotonic legato-glide counter per track */
    uint16_t trk_cpu_q8[N_TRACKS]; /* measured per-track CPU % (Q8.8) */
    float wave[64];             /* selected track live oscilloscope snapshot */
    uint8_t active_mask;        /* bitmask of tracks currently sounding */
    uint8_t arena_used_kb;      /* shared engine arena usage in KB */
    uint8_t arena_total_kb;
} voice_viz_t;

extern sample_bank_t g_sbank;
extern voice_viz_t   g_vviz;

void voice_init(void);
void voice_set_step_samples(float step_samps);
void voice_set_seq_clock(uint32_t tick, float tick_frac, uint8_t running);
void voice_lfo_sync_play_start(void);
void voice_set_scale(uint8_t scale, uint8_t root);
float voice_scale_note_f(int8_t note);
int  voice_sync_kit(const pattern_t *pat);
void voice_trigger(int trk, const pattern_t *pat, float note_st, float vel01, int step_idx);
void voice_midi_note_on(int trk, const pattern_t *pat, uint8_t midi_note, float vel01);
void voice_midi_note_off(int trk, uint8_t midi_note);
void voice_note_off(int trk);
void voice_panic(void);
void voice_lfo_reset(int trk);
const marbles_rseq_t *voice_lfo_viz_info(int trk, uint8_t *out_st_pos, float *out_step_ph,
                                         float *out_fade_env, uint8_t *out_oneshot_done);
int  voice_poll_rains_events(int trk, uint32_t *cursor, voice_rains_ev_t *out, int max_n);
int  voice_sample_gran_viz(int trk, float *scan_u, float g_u[SAMPLE_MAX_GRAINS],
                           float g_env[SAMPLE_MAX_GRAINS], uint8_t g_rev[SAMPLE_MAX_GRAINS]);

/* Crescent BARK transfer curve helpers (1:1 shared by DSP & verbatim Crescent BARK visual) */
float fl_bark_drive_gain(uint8_t mode, float k0);
float fl_bark_shape(uint8_t mode, float x, float k0, float k2);
int   fl_bark_overdriven(uint8_t mode, float x, float k0, float k2);

/* Exact Crescent exponential portamento time (0 -> 0s, 1..100 -> ~5 ms .. ~1.50 s) */
static inline float fl_glide_time_s(uint8_t glide_u8)
{
    if (glide_u8 == 0u) return 0.0f;
    float g01 = (float)glide_u8 * 0.01f;
    if (g01 > 1.0f) g01 = 1.0f;
    return 0.005f * fm_exp2f(g01 * 8.23f);
}

/* Dynamic Core 1 / Core 2 track balancer using measured per-track & FX CPU % */
uint8_t voice_plan_core2_mask(const pattern_t *pat, uint32_t c2_fx_pct);

/* Renders tracks selected by trk_mask using caller-owned scratch buffer tmp_buf[256] (safe to run Core 1 || Core 2!). */
void voice_render_mask(const pattern_t *pat, uint16_t tempo_bpm, uint8_t trk_mask, int sel_trk, float *tmp_buf,
                       float *dry_l, float *dry_r,
                       float *send_a_l, float *send_a_r,
                       float *send_b_l, float *send_b_r,
                       float *sc_mono, uint32_t n);

/* Copies per-track telemetry from 32-byte-aligned trk_rt[] into g_vviz on Core 1 AFTER Core 2 completes (zero false sharing). */
void voice_publish_viz(void);

/* Convenience single-core render of all 8 tracks. */
void voice_render_block(const pattern_t *pat, uint16_t tempo_bpm, int sel_trk,
                        float *dry_l, float *dry_r,
                        float *send_a_l, float *send_a_r,
                        float *send_b_l, float *send_b_r,
                        float *sc_mono, uint32_t n);
