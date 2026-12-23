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
    uint32_t ph_c, ph_m1, ph_m2, click_ph;
    float    env_amp, env_amp_mul;
    float    env_pitch, env_pitch_mul;
    float    env_snap, env_snap_mul;
    float    env_click, env_click_mul;
    float    svf_ic1, svf_ic2;
    float    noise_hold, noise_cnt;
    float    k[4];
    float    vel;
    float    clap_t;
} lxr_voice_t;

static inline __attribute__((always_inline)) float lxr_randf(uint32_t *st)
{
    uint32_t x = *st * 1664525u + 1013904223u;
    *st = x;
    return (float)((int32_t)x >> 8) * (1.0f / 8388608.0f);
}

/* Pure-register -60 dB parabolic sine on 32-bit unsigned phase (ZERO wrap, ZERO Flash LUT!) */
static inline __attribute__((always_inline)) float lxr_sin32(uint32_t p)
{
    float x = (float)(int32_t)p * (1.0f / 2147483648.0f);
    float y = 4.0f * x * (1.0f - fm_fabsf(x));
    return y * (0.775f + 0.225f * fm_fabsf(y));
}

static inline void lxr_voice_init(lxr_voice_t *v, uint8_t kind, uint32_t seed)
{
    v->kind = kind;
    v->active = 0;
    v->rng = seed ? seed : 0x4C585232u;
    v->ph_c = v->ph_m1 = v->ph_m2 = v->click_ph = 0u;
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
    v->ph_c = 0u;
    v->ph_m1 = 0u;
    v->ph_m2 = 0x40000000u;
    v->click_ph = 0u;
    v->env_amp = 1.0f;
    v->env_pitch = 1.0f;
    v->env_snap = 1.0f;
    v->env_click = 1.0f;
    v->clap_t = 0.0f;
    v->svf_ic1 = v->svf_ic2 = 0.0f;

    /* Musical decay-to-silence time (tau = dec_s / 4.5) so drum voices release CPU cleanly instead of lingering 4s! */
    float dec_s = 0.045f + decay01 * decay01 * 2.20f;
    if (v->kind == LXR_KIND_CYM) dec_s = 0.035f + decay01 * decay01 * 2.80f;
    float tau_samp = (dec_s * (1.0f / 4.5f)) * 44100.0f;
    if (tau_samp < 64.0f) tau_samp = 64.0f;
    v->env_amp_mul   = 1.0f - (1.0f / tau_samp);
    v->env_pitch_mul = 1.0f - (1.0f / ((0.012f + v->k[0] * 0.085f) * 44100.0f));
    v->env_snap_mul  = 1.0f - (1.0f / (0.0045f * 44100.0f));
    v->env_click_mul = 1.0f - (1.0f / (0.0030f * 44100.0f));
}

#ifdef PLAT_RAM_CODE
#define LXR_RAM_CODE PLAT_RAM_CODE
#else
#define LXR_RAM_CODE
#endif

static LXR_RAM_CODE __attribute__((noinline)) void lxr_voice_render(lxr_voice_t *__restrict v, float *__restrict out, uint32_t n)
{
    const float hz_to_u32 = 4294967296.0f / 44100.0f;
    uint32_t i;
    if (!v->active) {
        for (i = 0; i < n; i++) out[i] = 0.0f;
        return;
    }

    if (v->kind == LXR_KIND_DRUM) {
        float base_inc = v->base_hz * hz_to_u32;
        float fm_rat = 0.5f + v->k[2] * 3.5f;
        float fm_u32 = v->k[1] * v->k[1] * (0.55f * 4294967296.0f);
        float shp = v->k[2] * 0.65f;
        uint32_t clk_inc = (uint32_t)((1100.0f + v->k[3] * 2400.0f) * hz_to_u32);
        float k0s = 0.5f + v->k[0] * 5.5f;
        float k3s = v->k[3] * 3.0f;
        float k3g = v->k[3] * 0.85f;
        float vel = v->vel * 0.92f;
        uint32_t pc = v->ph_c, pm = v->ph_m1, pk = v->click_ph, rng = v->rng;
        float ea = v->env_amp, ep = v->env_pitch, es = v->env_snap, ec = v->env_click;
        float ma = v->env_amp_mul, mp = v->env_pitch_mul, ms = v->env_snap_mul, mc = v->env_click_mul;
        int has_clk = (ec > 0.001f && k3g > 0.005f);
        for (i = 0; i < n; i++) {
            float inc = base_inc * (1.0f + ep * k0s + es * k3s);
            pm += (uint32_t)(inc * fm_rat);
            pc += (uint32_t)inc;
            uint32_t cph = pc + (uint32_t)(int32_t)(lxr_sin32(pm) * fm_u32 * (0.25f + 0.75f * ep));
            float body = lxr_sin32(cph);
            if (shp > 0.05f) {
                float saw = (float)(int32_t)cph * (1.0f / 2147483648.0f);
                body += (saw - body) * shp;
            }
            float click = 0.0f;
            if (has_clk) {
                pk += clk_inc;
                click = (lxr_sin32(pk) + 0.5f * lxr_randf(&rng)) * ec * k3g;
                ec *= mc;
            }
            out[i] = (body * ea + click) * vel;
            ea *= ma; ep *= mp; es *= ms;
        }
        v->ph_c = pc; v->ph_m1 = pm; v->click_ph = pk; v->rng = rng;
        v->env_amp = ea; v->env_pitch = ep; v->env_snap = es; v->env_click = has_clk ? ec : 0.0f;
    } else if (v->kind == LXR_KIND_SNARE) {
        float base_inc = v->base_hz * 1.8f * hz_to_u32;
        float k2s = 0.4f + v->k[2] * 2.8f;
        float n_inc = 0.15f + v->k[1] * 0.85f;
        float g = 0.08f + v->k[1] * v->k[1] * 0.65f;
        float r = 1.4f - v->k[3] * 1.05f;
        if (r < 0.22f) r = 0.22f;
        float rg = r + g;
        float inv = 1.0f / (1.0f + g * rg);
        float mix = v->k[0];
        float b_mix = (1.0f - mix * 0.65f) * v->vel;
        float w_mix = (0.35f + mix * 1.15f) * v->vel;
        int do_clap = v->k[3] > 0.55f;
        uint32_t pc = v->ph_c, rng = v->rng;
        float ic1 = v->svf_ic1, ic2 = v->svf_ic2;
        float nh = v->noise_hold, nc = v->noise_cnt, ct = v->clap_t;
        float ea = v->env_amp, ep = v->env_pitch, es = v->env_snap;
        float ma = v->env_amp_mul, mp = v->env_pitch_mul, ms = v->env_snap_mul;
        for (i = 0; i < n; i++) {
            uint32_t inc = (uint32_t)(base_inc * (1.0f + ep * k2s + es * 1.5f));
            pc += inc;
            float body = (lxr_sin32(pc) + 0.25f * lxr_sin32(pc + (pc >> 1))) * ea;
            nc += n_inc;
            if (nc >= 1.0f) { nc -= 1.0f; nh = lxr_randf(&rng); }
            float hp = (nh - rg * ic1 - ic2) * inv;
            float bp = g * hp + ic1;
            ic1 = g * hp + bp;
            float lp = g * bp + ic2;
            ic2 = g * bp + lp;
            ct += (1.0f / 44100.0f);
            float we = ea;
            if (do_clap && ct < 0.036f) {
                float cyc = ct * 95.0f;
                we *= (1.0f - (cyc - (float)(int)cyc) * 0.7f);
            }
            out[i] = body * b_mix + (bp * 0.7f + hp * 0.5f) * we * w_mix;
            ea *= ma; ep *= mp; es *= ms;
        }
        v->ph_c = pc; v->rng = rng; v->svf_ic1 = ic1; v->svf_ic2 = ic2;
        v->noise_hold = nh; v->noise_cnt = nc; v->clap_t = ct;
        v->env_amp = ea; v->env_pitch = ep; v->env_snap = es;
        v->env_click *= 0.5f;
    } else if (v->kind == LXR_KIND_FM) {
        float base_inc = v->base_hz * hz_to_u32;
        float ratio = 0.5f + v->k[0] * 7.5f;
        float idx_u32 = v->k[1] * v->k[1] * (1.1f * 4294967296.0f);
        float k2s = v->k[2] * 4.5f;
        float k3s = v->k[3] * 2.5f;
        float k3g = v->k[3] * 0.6f;
        float vel = v->vel * 0.88f;
        uint32_t pc = v->ph_c, pm = v->ph_m1, rng = v->rng;
        float ea = v->env_amp, ep = v->env_pitch, es = v->env_snap, ec = v->env_click;
        float ma = v->env_amp_mul, mp = v->env_pitch_mul, ms = v->env_snap_mul, mc = v->env_click_mul;
        for (i = 0; i < n; i++) {
            float inc = base_inc * (1.0f + ep * k2s + es * k3s);
            pm += (uint32_t)(inc * ratio);
            pc += (uint32_t)inc;
            uint32_t cph = pc + (uint32_t)(int32_t)(lxr_sin32(pm) * idx_u32 * (0.2f + 0.8f * ea));
            float snap = lxr_randf(&rng) * ec * k3g;
            out[i] = (lxr_sin32(cph) * ea + snap) * vel;
            ea *= ma; ep *= mp; es *= ms; ec *= mc;
        }
        v->ph_c = pc; v->ph_m1 = pm; v->rng = rng;
        v->env_amp = ea; v->env_pitch = ep; v->env_snap = es; v->env_click = ec;
    } else {
        float fc = v->base_hz * 3.2f;
        uint32_t r1_inc = (uint32_t)(fc * (1.13f + v->k[0] * 3.87f) * hz_to_u32);
        uint32_t r2_inc = (uint32_t)(fc * (1.71f + v->k[1] * 4.93f) * hz_to_u32);
        uint32_t fc_inc = (uint32_t)(fc * hz_to_u32);
        uint32_t mod_u32 = (uint32_t)((0.125f * (0.3f + v->k[2] * 3.2f)) * 4294967296.0f);
        float g = 0.22f + v->k[3] * 0.68f;
        float rg = 0.55f + g;
        float inv = 1.0f / (1.0f + g * rg);
        float vel = v->vel * 0.85f;
        uint32_t pc = v->ph_c, pm1 = v->ph_m1, pm2 = v->ph_m2, rng = v->rng;
        float ic1 = v->svf_ic1, ic2 = v->svf_ic2;
        float ea = v->env_amp, ma = v->env_amp_mul;
        for (i = 0; i < n; i++) {
            pm1 += r1_inc;
            pm2 += r2_inc;
            pc += fc_inc;
            int32_t m = ((int32_t)pm1 < 0 ? -1 : 1) + ((int32_t)pm2 < 0 ? -1 : 1);
            uint32_t cph = pc + (uint32_t)(m * (int32_t)mod_u32);
            float raw = ((int32_t)cph < 0 ? -0.7f : 0.7f) + 0.3f * lxr_randf(&rng);
            float hp = (raw - rg * ic1 - ic2) * inv;
            float bp = g * hp + ic1;
            ic1 = g * hp + bp;
            ic2 = g * bp + (g * bp + ic2);
            out[i] = (hp * 0.75f + bp * 0.45f) * ea * vel;
            ea *= ma;
        }
        v->ph_c = pc; v->ph_m1 = pm1; v->ph_m2 = pm2; v->rng = rng;
        v->svf_ic1 = ic1; v->svf_ic2 = ic2;
        v->env_amp = ea; v->env_click *= 0.5f;
    }

    if (v->env_amp < 0.002f && v->env_click < 0.002f) {
        float fade = 1.0f, df = 1.0f / (float)(n ? n : 1u);
        for (i = 0; i < n; i++) { out[i] *= fade; fade -= df; }
        v->active = 0;
    }
}
