/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* Mutable Instruments Clouds' own reverb (third_party/vendor/mutable-instruments/clouds/dsp/fx/reverb.h, MIT,
 * Emilie Gillet: Griesinger/Dattorro topology, LFO-smeared allpass and modulated tank delay, 12-bit delay memory),
 * vendored unmodified and wrapped for C by crescent/clouds_reverb_wrap.cc. Replaces lib/reverb_plate.h for FX
 * (sounded sparse and metallic, and took ~54 KiB against this one's 32 KiB).
 *
 * The four controls are Clouds' own (granular_processor.cc maps its one REVERB knob onto them as
 * amount = r * 0.54, time = 0.35 + 0.63 * r, diffusion 0.7, input gain 0.2, lp = 0.6 + 0.37 * feedback). */
#pragma once
#include <stdint.h>

#define CLOUDS_REVERB_BUF_WORDS 16384u   /* Clouds' FxEngine<16384, FORMAT_12_BIT> */
#define CLOUDS_REVERB_OBJ_BYTES 192u     /* clouds::Reverb itself (checked by a static_assert in the wrapper) */

typedef struct {
    union {                              /* a plain C union for alignment, as state.h's plaits_storage */
        uint8_t bytes[CLOUDS_REVERB_OBJ_BYTES];
        double align_d;
        void *align_p;
    } obj;
    uint16_t buf[CLOUDS_REVERB_BUF_WORDS];
} clouds_reverb_t;

#ifdef __cplusplus
extern "C" {
#endif
void clouds_reverb_init(clouds_reverb_t *r);
/* amount: dry/wet crossfade 0..1 (Clouds mixes inside: out = in + (wet - in) * amount); time: decay 0..~0.98;
 * diffusion: 0..~0.75; lp: in-loop low-pass coefficient (higher = brighter), 0..1; input_gain: ~0.2 */
void clouds_reverb_set(clouds_reverb_t *r, float amount, float time, float diffusion, float lp, float input_gain);
/* one stereo frame, in place */
void clouds_reverb_process(clouds_reverb_t *r, float *l, float *rr);
/* n stereo frames, in place (amortizes call & Clouds FxEngine loop overhead across the audio block) */
void clouds_reverb_process_block(clouds_reverb_t *r, float *l, float *rr, uint32_t n);
/* Single-pass block reverb + post lo-damp HPF + M/S width + dry/wet mix (eliminates double copy) */
void clouds_reverb_process_mix(clouds_reverb_t *r, float *l, float *rr, uint32_t n,
                               float lo_c, float width_scale, float mix, float rv_lc[2]);
#ifdef __cplusplus
}
#endif
