/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* A plain-C wrapper around all 24 Mutable Instruments Plaits v1.2 synthesis engines (Emilie Gillet,
 * third_party/vendor/mutable-instruments/plaits, MIT; branded "Plaity" in Crescent's UI), compiled unmodified.
 * The engines don't malloc: each instance is placement-new'd into a caller-owned, fixed-size,
 * 16-byte-aligned byte buffer (PLAITS_VOICE_BYTES), with a small stmlib::BufferAllocator arena inside that same
 * buffer for the handful of engines that ask their allocator for scratch space. The technique -- placement new,
 * a BufferAllocator arena, one concrete Engine subclass instantiated per voice -- is the same one KARMA
 * (github.com/eatyourgreensstudio-dotcom/karma-fm1, GPL-3.0-only, firmware/mi/plx.cc) uses to run real Plaits on
 * this same JieLi pi32v2 toolchain family on actual FM-1 hardware; read for the pattern, not copied (this is an
 * independent implementation choosing a different, simpler subset of engines and a different storage layout).
 * See docs/ALPHA.md for which six engines, why, and the build plumbing (tools/build.py's new `cxx` support,
 * host/web only this alpha; the on-device path is scaffolded but unverified -- no JieLi toolchain here).
 * Plaits assumes a 47872.34 Hz sample rate baked into its tuning math (plaits/dsp/dsp.h's kCorrectedSampleRate);
 * this codebase runs at 44100 Hz. Rather than resample, plaits_voice_note_on shifts the note up by
 * 12*log2(47872.34/44100) semitones before handing it to the engine, which is Plaits' own frequency math, so the
 * pitch lands right once played back at 44100 Hz -- the same trick KARMA's plx.cc uses, for the same reason. */
#pragma once
#include <stdint.h>

enum {
    PLAITS_VIRTUAL_ANALOG, /* 2 detuned variable-shape oscillators, sync, crossfade: classic analog-style */
    PLAITS_WAVESHAPING,    /* a waveshaper driven by a variable-shape oscillator: wavefolding/distortion family */
    PLAITS_FM,             /* 2-operator FM, with a sub-oscillator */
    PLAITS_GRAIN,          /* FOF-style formant/grain synthesis */
    PLAITS_WAVETABLE,      /* a 3-dimensional wavetable scan */
    PLAITS_STRING,         /* Karplus-Strong-family plucked/bowed string physical model */
    PLAITS_SWARM,          /* 8-voice sawtooth/sine grain swarm */
    PLAITS_MODAL,          /* mallet-excited modal resonator */
    PLAITS_ADDITIVE,       /* 24-harmonic additive synthesizer (aux: 8-harmonic organ) */
    PLAITS_CHORD,          /* wavetable and divide-down organ/string machine chords */
    PLAITS_NOISE,          /* clocked noise processed by a multimode filter */
    PLAITS_PARTICLE,       /* resonant filtered dust particles with all-pass diffuser */
    PLAITS_BASS_DRUM,      /* analog 808 bass drum (aux: synthetic bass drum) */
    PLAITS_SNARE_DRUM,     /* analog 808 snare drum (aux: synthetic snare drum) */
    PLAITS_HI_HAT,         /* 808-style metallic hi-hat (aux: ring-mod metallic hi-hat) */
    PLAITS_SPEECH,              /* formant, SAM, and LPC speech synthesis */
    PLAITS_VIRTUAL_ANALOG_VCF,  /* Plaits 1.2: classic VA oscillator + resonant VCF */
    PLAITS_PHASE_DISTORTION,    /* Plaits 1.2: phase distortion and asymmetric modulation */
    PLAITS_WAVE_TERRAIN,        /* Plaits 1.2: 2D wave terrain synthesis */
    PLAITS_STRING_MACHINE,      /* Plaits 1.2: divide-down ensemble string machine */
    PLAITS_CHIPTUNE,            /* Plaits 1.2: chiptune arpeggiator/chord + NES triangle bass */
    PLAITS_SIX_OP_1,            /* Plaits 1.2: 6-operator DX7 FM synth (bank 1) */
    PLAITS_SIX_OP_2,            /* Plaits 1.2: 6-operator DX7 FM synth (bank 2) */
    PLAITS_SIX_OP_3,            /* Plaits 1.2: 6-operator DX7 FM synth (bank 3) */
    N_PLAITS_ENGINE
};

#define PLAITS_RENDER_BLOCK 24u             /* plaits/dsp/dsp.h's kMaxBlockSize: render in chunks this size or smaller */
/* Unified per-voice storage for the active Plaits Engine object + its stmlib::BufferAllocator scratch arena
 * (plaits_wrap.cc allocates the concrete Engine subclass from the front of the same arena rather than keeping a
 * separate 5.9 KiB EngineUnion beside it). Measured peak (object + arena) across all 24 engines on 64-bit host
 * is ParticleEngine at 16,632 B (StringEngine 15,952 B, Speech 15,128 B, SixOpEngine 11,464 B; RingsVoice
 * 14,912 B; tryad_t 12,640 B), fitting inside 16,768 B arena + 128 B Voice header = 16,896 B. */
#define PLAITS_VOICE_BYTES 16896u
/* Shared dynamic voice engine arena (47.25 KiB = 48,384 B, divisible by 2, 3, 4, and 16):
 *   2 voices (PARTICLE, or Plaits w/ LFO->OSC KA): 24,192 B/voice (Particle peaks at 16,712 B)
 *   3 voices (STRING/SPEECH/RINGS/TRYAD/SIX_OP/DRYAD): 16,128 B/voice (String peaks at 16,032 B)
 *   4 voices (all 18 remaining engines): 12,096 B/voice (peak <= 860 B)
 * Saves 19,200 B SRAM vs 4 x 16,896 B static per-voice buffers. */
#define VOICE_ARENA_BYTES 48384u


#ifdef __cplusplus
extern "C" {
#endif

/* storage: storage_bytes bytes, 8/16-byte aligned (from voice_arena).
 * Call once per voice slot whenever storage_bytes changes before any other plaits_voice_* call. */
void plaits_voice_init(void *storage, uint32_t storage_bytes);

/* Returns 1 if `engine` fits inside the storage_bytes passed to plaits_voice_init, 0 otherwise. */
int plaits_voice_engine_fits(const void *storage, int engine);

/* Destroys whichever engine is active (if any) and placement-constructs `engine` (PLAITS_*) in its place. Safe
 * to call again with the same engine (a clean Reset()). */
void plaits_voice_set_engine(void *storage, int engine);
int plaits_voice_get_engine(const void *storage);

void plaits_voice_note_on(void *storage, float note);
void plaits_voice_note_off(void *storage);
/* a new pitch for the sounding note, without a trigger: a legato glide (the engine's envelope/LPG carries on) */
void plaits_voice_set_note(void *storage, float note);

/* 0..1 each; mapped to Plaits' own timbre/morph/harmonics (EngineParameters), the three controls every engine
 * interprets in its own way -- the real Plaits "three main knobs". */
void plaits_voice_set_params(void *storage, float timbre01, float morph01, float harmonics01);
/* Master tempo in BPM used to auto-clock ChiptuneEngine's internal arpeggiator (1/32nd steps). */
void plaits_voice_set_tempo(float bpm);

/* Renders n (<= PLAITS_RENDER_BLOCK) mono samples into out, roughly -1..1. Every engine's Render() actually
 * produces two signals, `out` and a second `aux` one (e.g. Virtual Analog's two oscillators pre-crossfade,
 * FM's two operators separately); this wrapper used to throw `aux` away entirely. aux_mix01 (0..1) blends it
 * back in, additively, before the per-engine makeup gain and safety limiter: 0 reproduces the old out-only
 * behavior exactly. SEL's SELECT drives this for the six Plaits engines (docs/ALPHA.md); the three stand-in
 * oscillators have no aux signal and don't call this. */
void plaits_voice_render(void *storage, float *out, uint32_t n, float aux_mix01);

/* Direct Flash LUT readouts for Plaity live visuals (0 B extra ROM/RAM):
 * - plaits_wavshp_sample: exact WaveshapingEngine waveshaper+wavefolder+aux output at phase01 (0..1) and MIDI note
 * - plaits_wavtbl_sample: exact WavetableEngine bank/row/col waveform sample from wav_integrated_waves */
float plaits_wavshp_sample(float phase01, float timbre, float morph, float harm, float aux_mix, float note);
float plaits_wavtbl_sample(float phase01, float bank_k, float row_k, float col_k);
/* Direct Flash LUT readouts for SEL knob labels/values (0 B extra ROM):
 * - plaits_sixop_patch_name: copies the active DX7 patch's 10-char name from fm_patches_table[0..2] (trimmed)
 * - plaits_fm_ratio: returns the exact harmonic ratio from lut_fm_frequency_quantizer */
void plaits_sixop_patch_name(int bank012, float harmonics01, char out[12]);
float plaits_fm_ratio(float harmonics01);

#ifdef __cplusplus
}
#endif
