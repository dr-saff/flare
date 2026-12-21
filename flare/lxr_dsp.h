/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2012-2026 Erica Synths (LXR-02 DSP architecture)
 * Copyright (C) 2026 the Flare project
 *
 * Clean single-precision FM-1 port of the LXR-02 drum voices (DrumVoice, Snare, FM Perc, Cymbal/HiHat):
 * - DrumVoice: carrier + FM modulator + pitch decay EG + snap EG + transient click
 * - Snare: pitch-swept body + ZDF SVF clocked noise + multi-burst wire/snap
 * - FM Perc: high-index ratio FM + exponential pitch drop + snap click
 * - Cymbal: dual FM modulators summed into carrier (exact LXR CymbalVoice topology) + ZDF SVF shimmer
 */
#pragma once
#include <stdint.h>
#include "fastmath.h"

enum { LXR_KIND_DRUM = 0, LXR_KIND_SNARE, LXR_KIND_FM, LXR_KIND_CYM };

typedef struct {
    uint8_t  kind;
    uint8_t  active;
    uint32_t rng;
    float    base_hz;
    float    ph_c, ph_m1, ph_m2;
    float    env_amp, env_amp_mul;
    float    env_pitch, env_pitch_mul;
    float    env_snap, env_snap_mul;
    float    env_click, env_click_mul;
    float    click_ph;
    float    svf_ic1, svf_ic2;
    float    noise_hold, noise_cnt;
    float    k[4];
    float    vel;
    float    clap_t;
} lxr_voice_t;

static inline float lxr_randf(uint32_t *st)
{
    uint32_t x = *st * 1664525u + 1013904223u;
    *st = x;
    return (float)((int32_t)x >> 8) * (1.0f / 8388608.0f);
}

static inline float lxr_osc_shape(float ph, float shape01)
{
    /* Morph Sine -> Triangle -> Saw -> Square cleanly */
    float s = fm_sinf(ph * FM_TWO_PI);
    float tri = 1.0f - 4.0f * fm_fabsf(ph - 0.5f);
    float saw = 2.0f * ph - 1.0f;
    float sqr = ph < 0.5f ? 1.0f : -1.0f;
    if (shape01 < 0.333f) {
        float t = shape01 * 3.0f;
        return s + (tri - s) * t;
    } else if (shape01 < 0.666f) {
        float t = (shape01 - 0.333f) * 3.0f;
        return tri + (saw - tri) * t;
    } else {
        float t = (shape01 - 0.666f) * 3.0f;
        return saw + (sqr - saw) * t;
    }
}

static inline void lxr_voice_init(lxr_voice_t *v, uint8_t kind, uint32_t seed)
{
    v->kind = kind;
    v->active = 0;
    v->rng = seed ? seed : 0x4C585232u;
    v->ph_c = v->ph_m1 = v->ph_m2 = 0.0f;
    v->svf_ic1 = v->svf_ic2 = 0.0f;
    v->noise_hold = v->noise_cnt = 0.0f;
    v->k[0] = 0.5f; v->k[1] = 0.5f; v->k[2] = 0.5f; v->k[3] = 0.4f;
}

static inline void lxr_voice_set_params(lxr_voice_t *v, float k0, float k1, float k2, float k3)
{
    v->k[0] = k0; v->k[1] = k1; v->k[2] = k2; v->k[3] = k3;
}

static inline void lxr_voice_trigger(lxr_voice_t *v, float note_st, float decay01, float vel)
{
    v->base_hz = 440.0f * fm_exp2f((note_st - 69.0f) * (1.0f / 12.0f));
    if (v->base_hz < 22.0f) v->base_hz = 22.0f;
    if (v->base_hz > 8000.0f) v->base_hz = 8000.0f;
    v->vel = vel;
    v->active = 1;
    v->ph_c = 0.0f;
    v->ph_m1 = 0.0f;
    v->ph_m2 = 0.25f;
    v->env_amp = 1.0f;
    v->env_pitch = 1.0f;
    v->env_snap = 1.0f;
    v->env_click = 1.0f;
    v->click_ph = 0.0f;
    v->clap_t = 0.0f;
    v->svf_ic1 = v->svf_ic2 = 0.0f;

    float dec_s = 0.035f + decay01 * decay01 * 1.45f;
    if (v->kind == LXR_KIND_CYM) dec_s = 0.025f + decay01 * decay01 * 1.80f;
    v->env_amp_mul   = 1.0f - (1.0f / (dec_s * 44100.0f));
    v->env_pitch_mul = 1.0f - (1.0f / ((0.012f + v->k[0] * 0.085f) * 44100.0f));
    v->env_snap_mul  = 1.0f - (1.0f / (0.0045f * 44100.0f));
    v->env_click_mul = 1.0f - (1.0f / (0.0030f * 44100.0f));
}

static inline float lxr_voice_step(lxr_voice_t *v)
{
    if (!v->active) return 0.0f;
    const float inv_sr = 1.0f / 44100.0f;
    float out = 0.0f;

    if (v->kind == LXR_KIND_DRUM) {
        /* LXR DrumVoice: pitch EG + snap EG + FM modOsc + transient click */
        float sweep = 1.0f + v->env_pitch * (0.5f + v->k[0] * 5.5f) + v->env_snap * v->k[3] * 3.0f;
        float fc = v->base_hz * sweep;
        float fm_rat = 0.5f + v->k[2] * 3.5f;
        float fm_amt = v->k[1] * v->k[1] * 2.2f * (0.25f + 0.75f * v->env_pitch);

        v->ph_m1 += (fc * fm_rat) * inv_sr;
        if (v->ph_m1 >= 1.0f) v->ph_m1 -= fm_floorf(v->ph_m1);
        float mod = fm_sinf(v->ph_m1 * FM_TWO_PI);

        v->ph_c += fc * inv_sr;
        if (v->ph_c >= 1.0f) v->ph_c -= fm_floorf(v->ph_c);
        float cph = v->ph_c + mod * fm_amt * 0.25f;
        cph -= fm_floorf(cph);
        float body = lxr_osc_shape(cph, v->k[2] * 0.65f);

        /* Punchy transient click (short pitched burst + filtered noise) */
        v->click_ph += (1100.0f + v->k[3] * 2400.0f) * inv_sr;
        if (v->click_ph >= 1.0f) v->click_ph -= 1.0f;
        float click = (fm_sinf(v->click_ph * FM_TWO_PI) + 0.5f * lxr_randf(&v->rng)) * v->env_click * v->k[3] * 0.85f;
        out = (body * v->env_amp + click) * 0.92f;
    } else if (v->kind == LXR_KIND_SNARE) {
        /* LXR Snare: pitch-swept body osc + ZDF-SVF clocked noise + multi-burst wire/clap */
        float sweep = 1.0f + v->env_pitch * (0.4f + v->k[2] * 2.8f) + v->env_snap * 1.5f;
        float fc = v->base_hz * 1.8f * sweep;
        v->ph_c += fc * inv_sr;
        if (v->ph_c >= 1.0f) v->ph_c -= fm_floorf(v->ph_c);
        float body = (fm_sinf(v->ph_c * FM_TWO_PI) + 0.25f * fm_sinf(v->ph_c * FM_TWO_PI * 1.58f)) * v->env_amp;

        /* Clocked noise (k[1] controls both clock rate & SVF center freq) */
        v->noise_cnt += 0.15f + v->k[1] * 0.85f;
        if (v->noise_cnt >= 1.0f) {
            v->noise_cnt -= 1.0f;
            v->noise_hold = lxr_randf(&v->rng);
        }
        /* ZDF SVF bandpass/highpass for snare wire */
        float g = 0.08f + v->k[1] * v->k[1] * 0.65f;
        float r = 1.4f - v->k[3] * 1.05f;
        if (r < 0.22f) r = 0.22f;
        float hp = (v->noise_hold - (r + g) * v->svf_ic1 - v->svf_ic2) / (1.0f + g * (r + g));
        float bp = g * hp + v->svf_ic1;
        v->svf_ic1 = g * hp + bp;
        float lp = g * bp + v->svf_ic2;
        v->svf_ic2 = g * bp + lp;
        /* Wire / Clap burst envelope */
        v->clap_t += inv_sr;
        float wire_env = v->env_amp;
        if (v->k[3] > 0.55f && v->clap_t < 0.036f) {
            float cyc = v->clap_t * 95.0f;
            float frac = cyc - fm_floorf(cyc);
            wire_env *= (1.0f - frac * 0.7f);
        }
        float wire = (bp * 0.7f + hp * 0.5f) * wire_env;
        float mix = v->k[0];
        out = body * (1.0f - mix * 0.65f) + wire * (0.35f + mix * 1.15f);
    } else if (v->kind == LXR_KIND_FM) {
        /* LXR industrial FM perc: high-index ratio FM + exponential drop + metallic snap */
        float sweep = 1.0f + v->env_pitch * (v->k[2] * 4.5f) + v->env_snap * v->k[3] * 2.5f;
        float fc = v->base_hz * sweep;
        float ratio = 0.5f + v->k[0] * 7.5f;
        float idx = v->k[1] * v->k[1] * 5.5f * (0.2f + 0.8f * v->env_amp);
        v->ph_m1 += fc * ratio * inv_sr;
        if (v->ph_m1 >= 1.0f) v->ph_m1 -= fm_floorf(v->ph_m1);
        float m = fm_sinf(v->ph_m1 * FM_TWO_PI);
        v->ph_c += fc * inv_sr;
        if (v->ph_c >= 1.0f) v->ph_c -= fm_floorf(v->ph_c);
        float cph = v->ph_c + m * idx * 0.20f;
        cph -= fm_floorf(cph);
        float s = fm_sinf(cph * FM_TWO_PI);
        float snap = lxr_randf(&v->rng) * v->env_click * v->k[3] * 0.6f;
        out = (s * v->env_amp + snap) * 0.88f;
    } else {
        /* LXR CymbalVoice: dual FM modulators summed into carrier -> ZDF SVF metallic shimmer */
        float fc = v->base_hz * 3.2f;
        float r1 = 1.13f + v->k[0] * 3.87f;
        float r2 = 1.71f + v->k[1] * 4.93f;
        v->ph_m1 += fc * r1 * inv_sr;
        if (v->ph_m1 >= 1.0f) v->ph_m1 -= fm_floorf(v->ph_m1);
        v->ph_m2 += fc * r2 * inv_sr;
        if (v->ph_m2 >= 1.0f) v->ph_m2 -= fm_floorf(v->ph_m2);
        float mod = (v->ph_m1 < 0.5f ? 1.0f : -1.0f) + (v->ph_m2 < 0.5f ? 1.0f : -1.0f);
        mod *= 0.5f * (0.3f + v->k[2] * 3.2f);
        v->ph_c += fc * inv_sr;
        if (v->ph_c >= 1.0f) v->ph_c -= fm_floorf(v->ph_c);
        float cph = v->ph_c + mod * 0.25f;
        cph -= fm_floorf(cph);
        float raw = (cph < 0.5f ? 0.7f : -0.7f) + 0.3f * lxr_randf(&v->rng);

        /* ZDF SVF highpass/bandpass shimmer */
        float g = 0.22f + v->k[3] * 0.68f;
        float r = 0.55f;
        float hp = (raw - (r + g) * v->svf_ic1 - v->svf_ic2) / (1.0f + g * (r + g));
        float bp = g * hp + v->svf_ic1;
        v->svf_ic1 = g * hp + bp;
        v->svf_ic2 = g * bp + (g * bp + v->svf_ic2);
        out = (hp * 0.75f + bp * 0.45f) * v->env_amp * 0.85f;
    }

    v->env_amp   *= v->env_amp_mul;
    v->env_pitch *= v->env_pitch_mul;
    v->env_snap  *= v->env_snap_mul;
    v->env_click *= v->env_click_mul;
    if (v->env_amp < 0.0004f && v->env_click < 0.0004f) v->active = 0;
    return out * v->vel;
}
