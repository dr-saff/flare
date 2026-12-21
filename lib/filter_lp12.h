/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* A 12 dB/octave (2-pole) resonant low-pass filter: the topology-preserving-transform state-variable filter
 * (Vadim Zavalishin, "The Art of VA Filter Design"; the same structure is sometimes called a "cytomic" SVF).
 * Stable under modulation, cheap (no divides in the per-sample path), and only needs include/fastmath.h's
 * fm_tanf for the one-time coefficient recalculation on a cutoff/resonance change. Original implementation of a
 * well-documented, widely-used topology, not a port of anyone's code. */
#pragma once
#include "fastmath.h"

typedef struct {
    float g, k, a1, a2, a3;  /* coefficients, recalculated by filter_lp12_set */
    float ic1eq, ic2eq;      /* integrator state */
} filter_lp12_t;

static inline void filter_lp12_init(filter_lp12_t *f)
{
    f->g = f->k = f->a1 = f->a2 = f->a3 = 0.0f;
    f->ic1eq = f->ic2eq = 0.0f;
}

/* cutoff_hz: clamped under sample_rate/2 for stability. resonance01: 0 = gentle (Q ~0.5), 1 = near self-oscillation. */
static inline void filter_lp12_set(filter_lp12_t *f, float cutoff_hz, float resonance01, float sample_rate)
{
    float nyquist_guard = sample_rate * 0.49f;
    float q;
    if (cutoff_hz < 20.0f) cutoff_hz = 20.0f;
    if (cutoff_hz > nyquist_guard) cutoff_hz = nyquist_guard;
    resonance01 = fm_clampf(resonance01, 0.0f, 1.0f);
    q = 0.5f + resonance01 * resonance01 * 19.5f; /* 0.5 .. 20: audible resonance without an easy self-oscillate */

    f->g = fm_tanf(FM_PI * cutoff_hz / sample_rate);
    f->k = 1.0f / q;
    f->a1 = 1.0f / (1.0f + f->g * (f->g + f->k));
    f->a2 = f->g * f->a1;
    f->a3 = f->g * f->a2;
}

/* One sample through the filter; returns the low-pass output. */
static inline float filter_lp12_process(filter_lp12_t *f, float in)
{
    float v3 = in - f->ic2eq;
    float v1 = f->a1 * f->ic1eq + f->a2 * v3;
    float v2 = f->ic2eq + f->a2 * f->ic1eq + f->a3 * v3;
    f->ic1eq = 2.0f * v1 - f->ic1eq;
    f->ic2eq = 2.0f * v2 - f->ic2eq;
    return fm_flush(v2);
}
