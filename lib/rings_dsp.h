/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* Plain-C wrapper around vendored Mutable Instruments Rings DSP (Emilie Gillet, MIT,
 * third_party/vendor/mutable-instruments/rings, compiled unmodified).
 *
 * Zero extra SRAM contract:
 *  - Voice mode (OSC_RINGS): placement-new'd inside voice_t.plaits_storage.bytes (18,432 B).
 *  - FX mode (FX_RINGS): placement-new'd inside fx_slot_t.mem.grain_buf (96,000 B).
 *
 * Rings' frequency math assumes kSampleRate = 48000 Hz; Crescent runs at 44100 Hz.
 * Both wrappers apply +12*log2(48000/44100) = +1.46665 semitones so concert pitch lands accurately. */
#pragma once
#include <stddef.h>
#include <stdint.h>

enum {
    RINGS_MODEL_MODAL = 0,       /* Modal Resonator (24-mode SVF bank) */
    RINGS_MODEL_SYMPATHETIC = 1, /* Sympathetic Strings (Karplus-Strong harmonic chord bank) */
    RINGS_MODEL_STRING = 2,      /* Modulated String (dispersion + curved bridge) */
    RINGS_MODEL_FM = 3,          /* Resonant 2-op FM Voice */
    N_RINGS_MODEL
};

#define RINGS_RENDER_BLOCK 24u /* matches PLAITS_RENDER_BLOCK & rings::kMaxBlockSize */

typedef struct {
    float structure;   /* 0..1: K1 (inharmonicity / chord / dispersion / FM ratio) */
    float brightness;  /* 0..1: K2 (spectral tilt / damping filter / FM index) */
    float damping;     /* 0..1: K3 (resonator ring / decay) */
    float tune_st;     /* -24..+24 st: K4 (FX tuning offset around base_note) */
    float base_note;   /* MIDI note (e.g. 60.0f) tracked from active synth voices */
    uint8_t model;     /* RINGS_MODEL_* */
} rings_fx_params_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Voice API (storage must be at least PLAITS_VOICE_BYTES = 18,432 B, 8-byte aligned). */
void rings_voice_init(void *storage, int model);
void rings_voice_set_model(void *storage, int model);
void rings_voice_note_on(void *storage, float note, float vel);
void rings_voice_set_note(void *storage, float note);
void rings_voice_set_params(void *storage, float structure, float brightness, float damping, float position);
void rings_voice_render(void *storage, float *out, uint32_t n);

/* FX API (workspace must be at least 96,000 B, 8-byte aligned — fx_slot_t.mem.grain_buf). */
void rings_fx_init(void *workspace, size_t workspace_bytes, int model);
void rings_fx_process_block(void *workspace, const rings_fx_params_t *p,
                            const float *in, float *out_l, float *out_r, uint32_t n);

/* Shared 4096-point pre-scaled float sine LUT already resident in Flash (0..4095 = 0..2*pi, 1024-sample cosine overlap). */
const float *rings_sine_lut(void);

#ifdef __cplusplus
}
#endif
