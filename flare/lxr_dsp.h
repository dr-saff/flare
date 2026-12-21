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

/* Pure-register -60 dB parabolic sine on ph in [0, 1) (zero Flash LUT hits, ~6 cycles) */
static inline float lxr_sin01(float ph)
{
    float x = ph * 2.0f - 1.0f; /* -1..+1 */
    float y = 4.0f * x * (1.0f - fm_fabsf(x));
    return y * (0.775f + 0.225f * fm_fabsf(y));
}

static inline float lxr_wrap01(float ph)
{
    while (ph >= 1.0f) ph -= 1.0f;
    while (ph < 0.0f)  ph += 1.0f;
    return ph;
}

static inline float lxr_osc_shape(float ph, float shape01)
{
    /* Morph Sine -> Triangle -> Saw -> Square cleanly */
    if (shape01 < 0.333f) {
        float s = lxr_sin01(ph);
        float tri = 1.0f - 4.0f * fm_fabsf(ph - 0.5f);
        return s + (tri - s) * (shape01 * 3.0f);
    } else if (shape01 < 0.666f) {
        float tri = 1.0f - 4.0f * fm_fabsf(ph - 0.5f);
        float saw = 2.0f * ph - 1.0f;
        return tri + (saw - tri) * ((shape01 - 0.333f) * 3.0f);
    } else {
        float saw = 2.0f * ph - 1.0f;
        float sqr = ph < 0.5f ? 1.0f : -1.0f;
        return saw + (sqr - saw) * ((shape01 - 0.666f) * 3.0f);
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

static inline void lxr_voice_render(lxr_voice_t *v, float *out, uint32_t n)
{
    const float inv_sr = 1.0f / 44100.0f;
    uint32_t i;
    if (!v->active) {
        for (i = 0; i < n; i++) out[i] = 0.0f;
        return;
    }

    if (v->kind == LXR_KIND_DRUM) {
        float fm_rat = 0.5f + v->k[2] * 3.5f;
        float fm_base = v->k[1] * v->k[1] * 2.2f;
        float shp = v->k[2] * 0.65f;
        float clk_inc = (1100.0f + v->k[3] * 2400.0f) * inv_sr;
        float k0s = 0.5f + v->k[0] * 5.5f;
        float k3s = v->k[3] * 3.0f;
        float k3g = v->k[3] * 0.85f;
        for (i = 0; i < n; i++) {
            float sweep = 1.0f + v->env_pitch * k0s + v->env_snap * k3s;
            float fc = v->base_hz * sweep;
            float fm_amt = fm_base * (0.25f + 0.75f * v->env_pitch);
            v->ph_m1 = lxr_wrap01(v->ph_m1 + (fc * fm_rat) * inv_sr);
            float mod = lxr_sin01(v->ph_m1);
            v->ph_c = lxr_wrap01(v->ph_c + fc * inv_sr);
            float cph = lxr_wrap01(v->ph_c + mod * fm_amt * 0.25f);
            float body = lxr_osc_shape(cph, shp);
            v->click_ph += clk_inc;
            if (v->click_ph >= 1.0f) v->click_ph -= 1.0f;
            float click = (lxr_sin01(v->click_ph) + 0.5f * lxr_randf(&v->rng)) * v->env_click * k3g;
            out[i] = (body * v->env_amp + click) * 0.92f * v->vel;
            v->env_amp   *= v->env_amp_mul;
            v->env_pitch *= v->env_pitch_mul;
            v->env_snap  *= v->env_snap_mul;
            v->env_click *= v->env_click_mul;
        }
    } else if (v->kind == LXR_KIND_SNARE) {
        float k2s = 0.4f + v->k[2] * 2.8f;
        float n_inc = 0.15f + v->k[1] * 0.85f;
        float g = 0.08f + v->k[1] * v->k[1] * 0.65f;
        float r = 1.4f - v->k[3] * 1.05f;
        if (r < 0.22f) r = 0.22f;
        float rg = r + g;
        float inv = 1.0f / (1.0f + g * rg);
        float mix = v->k[0];
        float b_mix = 1.0f - mix * 0.65f;
        float w_mix = 0.35f + mix * 1.15f;
        int do_clap = v->k[3] > 0.55f;
        for (i = 0; i < n; i++) {
            float sweep = 1.0f + v->env_pitch * k2s + v->env_snap * 1.5f;
            float fc = v->base_hz * 1.8f * sweep;
            v->ph_c = lxr_wrap01(v->ph_c + fc * inv_sr);
            float ph2 = lxr_wrap01(v->ph_c * 1.58f);
            float body = (lxr_sin01(v->ph_c) + 0.25f * lxr_sin01(ph2)) * v->env_amp;
            v->noise_cnt += n_inc;
            if (v->noise_cnt >= 1.0f) {
                v->noise_cnt -= 1.0f;
                v->noise_hold = lxr_randf(&v->rng);
            }
            float hp = (v->noise_hold - rg * v->svf_ic1 - v->svf_ic2) * inv;
            float bp = g * hp + v->svf_ic1;
            v->svf_ic1 = g * hp + bp;
            float lp = g * bp + v->svf_ic2;
            v->svf_ic2 = g * bp + lp;
            v->clap_t += inv_sr;
            float wire_env = v->env_amp;
            if (do_clap && v->clap_t < 0.036f) {
                float cyc = v->clap_t * 95.0f;
                float frac = cyc - (float)(int)cyc;
                wire_env *= (1.0f - frac * 0.7f);
            }
            float wire = (bp * 0.7f + hp * 0.5f) * wire_env;
            out[i] = (body * b_mix + wire * w_mix) * v->vel;
            v->env_amp   *= v->env_amp_mul;
            v->env_pitch *= v->env_pitch_mul;
            v->env_snap  *= v->env_snap_mul;
            v->env_click *= v->env_click_mul;
        }
    } else if (v->kind == LXR_KIND_FM) {
        float ratio = 0.5f + v->k[0] * 7.5f;
        float idx_base = v->k[1] * v->k[1] * 5.5f;
        float k2s = v->k[2] * 4.5f;
        float k3s = v->k[3] * 2.5f;
        float k3g = v->k[3] * 0.6f;
        for (i = 0; i < n; i++) {
            float sweep = 1.0f + v->env_pitch * k2s + v->env_snap * k3s;
            float fc = v->base_hz * sweep;
            float idx = idx_base * (0.2f + 0.8f * v->env_amp);
            v->ph_m1 = lxr_wrap01(v->ph_m1 + fc * ratio * inv_sr);
            float m = lxr_sin01(v->ph_m1);
            v->ph_c = lxr_wrap01(v->ph_c + fc * inv_sr);
            float cph = lxr_wrap01(v->ph_c + m * idx * 0.20f);
            float s = lxr_sin01(cph);
            float snap = lxr_randf(&v->rng) * v->env_click * k3g;
            out[i] = (s * v->env_amp + snap) * 0.88f * v->vel;
            v->env_amp   *= v->env_amp_mul;
            v->env_pitch *= v->env_pitch_mul;
            v->env_snap  *= v->env_snap_mul;
            v->env_click *= v->env_click_mul;
        }
    } else {
        float fc = v->base_hz * 3.2f;
        float r1_inc = fc * (1.13f + v->k[0] * 3.87f) * inv_sr;
        float r2_inc = fc * (1.71f + v->k[1] * 4.93f) * inv_sr;
        float fc_inc = fc * inv_sr;
        float mod_g = 0.125f * (0.3f + v->k[2] * 3.2f);
        float g = 0.22f + v->k[3] * 0.68f;
        float rg = 0.55f + g;
        float inv = 1.0f / (1.0f + g * rg);
        for (i = 0; i < n; i++) {
            v->ph_m1 = lxr_wrap01(v->ph_m1 + r1_inc);
            v->ph_m2 = lxr_wrap01(v->ph_m2 + r2_inc);
            float mod = ((v->ph_m1 < 0.5f ? 1.0f : -1.0f) + (v->ph_m2 < 0.5f ? 1.0f : -1.0f)) * mod_g;
            v->ph_c = lxr_wrap01(v->ph_c + fc_inc);
            float cph = lxr_wrap01(v->ph_c + mod);
            float raw = (cph < 0.5f ? 0.7f : -0.7f) + 0.3f * lxr_randf(&v->rng);
            float hp = (raw - rg * v->svf_ic1 - v->svf_ic2) * inv;
            float bp = g * hp + v->svf_ic1;
            v->svf_ic1 = g * hp + bp;
            v->svf_ic2 = g * bp + (g * bp + v->svf_ic2);
            out[i] = (hp * 0.75f + bp * 0.45f) * v->env_amp * 0.85f * v->vel;
            v->env_amp   *= v->env_amp_mul;
            v->env_pitch *= v->env_pitch_mul;
            v->env_snap  *= v->env_snap_mul;
            v->env_click *= v->env_click_mul;
        }
    }

    if (v->env_amp < 0.0004f && v->env_click < 0.0004f) v->active = 0;
}
