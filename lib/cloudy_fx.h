/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* C interface to Crescent's Cloudy FX modes (homage to Mutable Instruments Clouds' Stretch,
 * Looping Delay, and Spectral Madness modes, adapted from vendored MIT-licensed DSP to run
 * inside Crescent's existing 155 KiB FX workspace on the M-VAVE FM-1's second core).
 *
 * Workspace contract: caller passes fx->grain_buf (at least 158,760 bytes). All state and
 * audio/FFT buffers are placed inside that workspace — zero extra static SRAM. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CLOUDY_MODE_STRETCH = 0,
    CLOUDY_MODE_LOOP = 1,
    CLOUDY_MODE_SPECTRAL = 2
};

typedef struct {
    float position;     /* 0..1: K1 (buffer scrub / delay time / spectral texture slot) */
    float size;         /* 0..1: K2 (WSOLA window / loop length & shifter grain / spectral warp) */
    float k3;           /* 0..1: K3 (Stretch & Loop: feedback; Spectral: density/refresh+phase) */
    float texture;      /* 0..1: K4 (Stretch & Loop: LP/HP + diffuser; Spectral: quantization) */
    float pitch_st;     /* -24..+24 semitones (ALGORITHM encoder) */
    float stereo;       /* 0..1: Page 2 K1 STEREO spread/decorrelation */
    float smear;        /* 0..1: Page 2 K3 extra diffusion wash */
    float extra_fb;     /* 0..1: Page 2 KS feedback (Spectral frame feedback) */
    uint8_t freeze;     /* 0/1 (Page 2 KA or OCT- + OCT+ toggle) */
    uint8_t mode;       /* CLOUDY_MODE_* */
    uint8_t lofi;       /* 0=HI-FI 16-bit, 1=LO-FI 8-bit u-law half-rate (Stretch/Loop) */
} cloudy_params_t;

#define CLOUDY_WAVE_BINS 108

typedef struct {
    uint8_t spec[16];   /* Spectral: 16 log-spaced output magnitude bars (0..255) */
    union {
        uint8_t wave[CLOUDY_WAVE_BINS]; /* Stretch: captured buffer peak envelope (0..255, oldest..newest) */
        uint8_t slot_spec[6][16];       /* Spectral: 6 stored memory slots x 16 log-spaced bands (0..255) */
    };
    float head01;       /* Stretch/Loop: write head position 0..1 */
    float play01;       /* Stretch/Loop: active play/splice position 0..1 */
    float loop_len01;   /* Loop frozen: normalized loop duration 0..1 */
    uint8_t active;     /* 1 when initialized and matching mode */
} cloudy_viz_t;

/* Initialize (and zero) the workspace for the selected CLOUDY_MODE_*. */
void cloudy_fx_init(void *workspace, size_t workspace_bytes, int mode);

/* Process one mono input sample at 44.1 kHz, producing stereo wet output (out_l, out_r). */
void cloudy_fx_process(void *workspace, const cloudy_params_t *p, float in, float *out_l, float *out_r);

/* Process n mono input samples at 44.1 kHz, producing stereo wet output (out_l[n], out_r[n]). */
void cloudy_fx_process_block(void *workspace, const cloudy_params_t *p, const float *in,
                             float *out_l, float *out_r, uint32_t n);

/* Snapshot lightweight telemetry for the FX screen visualization (safe from main loop). */
void cloudy_fx_viz(const void *workspace, int mode, cloudy_viz_t *out);

/* Maximum live delay time in seconds for Cloudy Looping Delay (exact buffer capacity minus crossfade). */
float cloudy_fx_loop_max_s(const void *workspace);

#ifdef __cplusplus
}
#endif
