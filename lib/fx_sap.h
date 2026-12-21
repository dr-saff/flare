/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* SAP: 5-algorithm unconventional stereo phase / chorus hybrid FX engine (runs on Core 2 inside fx_slot_t.mem.grain_buf,
 * 0 B extra static SRAM, strict single-precision float only, zero 64-bit multiplies).
 *
 *   0 LATEX : Self-PM / Cross-FM Through-Zero Flanger (audio bends delay time + L/R cross-FM across TZ null)
 *   1 WOUND : Ghost-Multiply Phaser (morphs dry + AP(dry) -> dry * AP(dry) pitch-coherent self-ring-mod)
 *   2 CONE  : Kleimola Audio-Rate All-Pass FM (12-stage quadrature audio-rate sine / S&H all-pass coeff modulation)
 *   3 SLICE : Starved-BBD Lorenz Chaos Swarm (3D Lorenz ODE multi-tap drift + variable-clock BBD aliasing + sputter)
 *   4 BURL  : Whirlpool Feber Mashup (envelope-bent counter-rotating 16th-order Hilbert SSB + wavefold <-> L*R x-ring) */
#pragma once
#include <stdint.h>
#include "fastmath.h"

#define SAP_BUF_LEN   4096u
#define SAP_BUF_MASK  (SAP_BUF_LEN - 1u)
#define SAP_REF_LEN   2048u
#define SAP_REF_MASK  (SAP_REF_LEN - 1u)
#define SAP_AP_STAGES 12
#define SAP_LOR_LEN   256u
#define SAP_LOR_MASK  (SAP_LOR_LEN - 1u)

typedef struct {
    float ax1[4], ax2[4], ay1[4], ay2[4];
    float bx1[4], bx2[4], by1[4], by2[4];
    float delay_a;
} sap_hilb_t;

/* Lives inside fx_slot_t.mem.grain_buf (96,000 B); sizeof(sap_state_t) is ~42 KiB.
 * Hot scalars, all-pass, and Hilbert state live at offset 0 for single-instruction PI32V2 addressing. */
typedef struct {
    uint32_t w;
    uint32_t rng;
    float y_l, y_r;
    float lp_l, lp_r;
    float mod_lp;
    float ph_c, ph_s;             /* primary quadrature phasor (cos, sin) */
    float burl_cl, burl_sl;       /* BURL L SSB carrier unit phasor */
    float burl_cr, burl_sr;       /* BURL R SSB carrier unit phasor */
    float ph_frac;                /* CONE 0..1 phase for S&H trigger */
    float sh_l, sh_r;             /* CONE stepped S&H held values */
    float env;                    /* input amplitude envelope */
    float a_l, a_r;               /* cached all-pass coefficients */
    float lx, ly, lz;             /* SLICE 3D Lorenz attractor state */
    float clk_l, clk_r;           /* SLICE variable BBD sample-hold clocks */
    float hold_l, hold_r;         /* SLICE held BBD samples */
    float dc_x[2], dc_y[2];       /* per-slot stereo DC blocker */
    uint16_t lor_head;
    uint16_t lor_div;
    uint8_t  last_mode;
    float z_l[SAP_AP_STAGES];
    float z_r[SAP_AP_STAGES];
    sap_hilb_t hl, hr;
    /* Large delay lines & Lorenz trail placed at the END so all hot state stays within small immediate offsets */
    int8_t   lor_x[SAP_LOR_LEN];  /* quantized lx * 4 (-127..127) */
    int8_t   lor_z[SAP_LOR_LEN];  /* quantized (lz - 25) * 4 (-127..127) */
    float buf_l[SAP_BUF_LEN];     /* 16,384 B */
    float buf_r[SAP_BUF_LEN];     /* 16,384 B */
    float ref_buf[SAP_REF_LEN];   /*  8,192 B (LATEX through-zero reference tap) */
} sap_state_t;

#if defined(__GNUC__) || defined(__clang__)
#define SAP_NOINLINE __attribute__((noinline))
#define SAP_INLINE   static inline __attribute__((always_inline))
#else
#define SAP_NOINLINE
#define SAP_INLINE   static inline
#endif
#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define SAP_MINSIZE __attribute__((minsize))
#endif
#endif
#ifndef SAP_MINSIZE
#define SAP_MINSIZE
#endif

/* Fast 1-NR inverse square root (<0.175% rel error, strictly monotonic C-inf, 0 fdiv). */
SAP_INLINE float sap_rsqrt1(float x)
{
    union { float f; uint32_t u; } v;
    float y;
    v.f = x;
    v.u = 0x5f3759dfu - (v.u >> 1);
    y = v.f;
    return y * (1.5f - 0.5f * x * y * y);
}

/* Division-free C1-continuous cubic soft-clipper in [-1, +1] (NaN-safe, unity slope at 0, 0 fdiv). */
static SAP_NOINLINE SAP_MINSIZE float sap_tanh(float x)
{
    if (fm_fabsf(x) < 1.5f)
        return x * (1.0f - (4.0f / 27.0f) * x * x);
    return (x >= 1.5f) ? 1.0f : ((x <= -1.5f) ? -1.0f : 0.0f);
}

static SAP_NOINLINE SAP_MINSIZE float sap_fold_tri(float x)
{
    float t = (x + 1.0f) * 0.25f;
    t -= fm_floorf(t);
    return 1.0f - 4.0f * fm_fabsf(t - 0.5f);
}

SAP_INLINE float sap_rand(uint32_t *rng)
{
    uint32_t s = (*rng) * 1664525u + 1013904223u;
    *rng = s;
    return (float)(int32_t)(s >> 8) * (1.0f / 8388608.0f);
}

/* Fast unchecked linear delay read for taps known to be inside [1, mask - 2]. */
static SAP_NOINLINE SAP_MINSIZE float sap_read_lin_raw(const float *__restrict buf, uint32_t mask, uint32_t w, float d)
{
    uint32_t di = (uint32_t)d;
    float f = d - (float)di;
    uint32_t i0 = (w - di) & mask;
    uint32_t i1 = (i0 - 1u) & mask;
    return buf[i0] + f * (buf[i1] - buf[i0]);
}

/* Warm asymmetric analog tape/BBD saturator (C-inf soft knee, even+odd warmth, strictly monotonic, 0 fdiv). */
static SAP_NOINLINE SAP_MINSIZE float sap_warm_sat(float x)
{
    float b = x + 0.22f;
    return b * sap_rsqrt1(1.0f + b * b) - 0.214862f;
}

/* Smoothly bounds delay offset inside (-lo_lim, +hi_lim) with zero hard-clamp aliasing corners. */
static SAP_NOINLINE SAP_MINSIZE float sap_soft_off(float u, float lo_lim, float hi_lim)
{
    float lim = u < 0.0f ? lo_lim : hi_lim;
    return u * lim * sap_rsqrt1(lim * lim + u * u + 1.0f);
}

/* 4-point Catmull-Rom cubic Hermite delay reader: eliminates linear-interp zipper/aliasing under audio-rate PM/FM. */
static SAP_NOINLINE SAP_MINSIZE float sap_read_delay_cubic(const float *__restrict buf, uint32_t mask, uint32_t w, float d)
{
    float max_d = (float)(mask - 3u);
    uint32_t di, i0, im1, i1, i2;
    float f, ym1, y0, y1, y2, c1, c2, c3;
    if (d < 2.0f) d = 2.0f;
    if (d > max_d) d = max_d;
    di = (uint32_t)d;
    f = d - (float)di;
    i0  = (w - di) & mask;
    im1 = (i0 + 1u) & mask;
    i1  = (i0 - 1u) & mask;
    i2  = (i0 - 2u) & mask;
    ym1 = buf[im1]; y0 = buf[i0]; y1 = buf[i1]; y2 = buf[i2];
    c1 = 0.5f * (y1 - ym1);
    c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
    return ((c3 * f + c2) * f + c1) * f + y0;
}

static SAP_NOINLINE SAP_MINSIZE void sap_renorm(float *pc, float *ps)
{
    float c = *pc, s = *ps;
    float inv = fm_rsqrtf(c * c + s * s + 1e-12f);
    *pc = c * inv;
    *ps = s * inv;
}

/* Exact small-angle cos/sin for |x| <= 0.15 rad (<2e-7 error, zero trig calls in Burl loop). */
static SAP_NOINLINE SAP_MINSIZE void sap_small_sincos(float x, float *oc, float *os)
{
    float x2 = x * x;
    *oc = 1.0f - x2 * (0.5f - x2 * (1.0f / 24.0f));
    *os = x * (1.0f - x2 * (1.0f / 6.0f));
}

static SAP_NOINLINE SAP_MINSIZE void sap_wound_ap_svf(float hz, float *a, float *f)
{
    float w = FM_PI * fm_clampf(hz, 45.0f, 10500.0f) * (1.0f / 44100.0f);
    float s = fm_sinf(w), c = fm_cosf(w);
    *a = (s - c) / (s + c);
    *f = fm_clampf(2.0f * s, 0.006f, 1.32f);
}

/* Olli Niemitalo 16th-order dual-branch IIR Hilbert transformer (0.70 deg max error 30 Hz..19 kHz @ 44.1 kHz).
 * Coefficients are a^2 for H(z) = (z^-2 - c) / (1 - c*z^-2), with 1-sample delay on branch A. */
static const float SAP_HILB_A[4] = {
    0.4794008655f, 0.8762184935f, 0.9765975895f, 0.9974992559f
};
static const float SAP_HILB_B[4] = {
    0.1617584983f, 0.7330289323f, 0.9453497003f, 0.9905991567f
};

static SAP_NOINLINE SAP_MINSIZE void sap_hilb_step(sap_hilb_t *__restrict h, float x, float *__restrict out_i, float *__restrict out_q)
{
    float a = x, b = x;
    int s;
    for (s = 0; s < 4; s++) {
        float c = SAP_HILB_A[s];
        float y = c * (h->ay2[s] - a) + h->ax2[s];
        h->ax2[s] = h->ax1[s]; h->ax1[s] = a;
        h->ay2[s] = h->ay1[s]; h->ay1[s] = y;
        a = y;
    }
    *out_i = h->delay_a;
    h->delay_a = a;
    for (s = 0; s < 4; s++) {
        float c = SAP_HILB_B[s];
        float y = c * (h->by2[s] - b) + h->bx2[s];
        h->bx2[s] = h->bx1[s]; h->bx1[s] = b;
        h->by2[s] = h->by1[s]; h->by1[s] = y;
        b = y;
    }
    *out_q = b;
}

static SAP_NOINLINE SAP_MINSIZE void sap_clear_filters(sap_state_t *st)
{
    int i;
    for (i = 0; i < SAP_AP_STAGES; i++) { st->z_l[i] = 0.0f; st->z_r[i] = 0.0f; }
    for (i = 0; i < 4; i++) {
        st->hl.ax1[i] = st->hl.ax2[i] = st->hl.ay1[i] = st->hl.ay2[i] = 0.0f;
        st->hl.bx1[i] = st->hl.bx2[i] = st->hl.by1[i] = st->hl.by2[i] = 0.0f;
        st->hr.ax1[i] = st->hr.ax2[i] = st->hr.ay1[i] = st->hr.ay2[i] = 0.0f;
        st->hr.bx1[i] = st->hr.bx2[i] = st->hr.by1[i] = st->hr.by2[i] = 0.0f;
    }
    st->hl.delay_a = 0.0f;
    st->hr.delay_a = 0.0f;
    st->y_l = st->y_r = 0.0f;
    st->lp_l = st->lp_r = 0.0f;
    st->mod_lp = 0.0f;
    st->dc_x[0] = st->dc_x[1] = 0.0f;
    st->dc_y[0] = st->dc_y[1] = 0.0f;
    st->clk_l = st->clk_r = 0.0f;
    st->hold_l = st->hold_r = 0.0f;
    st->ph_c = 1.0f; st->ph_s = 0.0f;
    st->burl_cl = 1.0f; st->burl_sl = 0.0f;
    st->burl_cr = 1.0f; st->burl_sr = 0.0f;
    st->ph_frac = 0.0f;
    st->a_l = st->a_r = 0.0f;
}

static SAP_NOINLINE SAP_MINSIZE void sap_lorenz_push(sap_state_t *st)
{
    int32_t qx = (int32_t)fm_floorf(fm_clampf(st->lx * 4.0f, -127.0f, 127.0f) + 0.5f);
    int32_t qz = (int32_t)fm_floorf(fm_clampf((st->lz - 25.0f) * 4.0f, -127.0f, 127.0f) + 0.5f);
    st->lor_x[st->lor_head] = (int8_t)qx;
    st->lor_z[st->lor_head] = (int8_t)qz;
    st->lor_head = (uint16_t)((st->lor_head + 1u) & SAP_LOR_MASK);
}

static SAP_NOINLINE SAP_MINSIZE void sap_init(sap_state_t *st, uint32_t seed)
{
    uint32_t i;
    for (i = 0; i < SAP_BUF_LEN; i++) { st->buf_l[i] = 0.0f; st->buf_r[i] = 0.0f; }
    for (i = 0; i < SAP_REF_LEN; i++) st->ref_buf[i] = 0.0f;
    sap_clear_filters(st);
    st->w = 0u;
    st->rng = seed ? seed : 0x53415021u;
    st->env = 0.0f;
    st->sh_l = 0.25f;
    st->sh_r = -0.25f;
    st->lx = 0.1f; st->ly = 0.0f; st->lz = 20.0f;
    st->lor_head = 0u;
    st->lor_div = 0u;
    /* Warm-start Lorenz trail so SLICE's stump veins are immediately rich on entry */
    for (i = 0; i < SAP_LOR_LEN + 64u; i++) {
        int s;
        for (s = 0; s < 4; s++) {
            float h = 0.005f;
            float dx = 10.0f * (st->ly - st->lx);
            float dy = st->lx * (28.0f - st->lz) - st->ly;
            float dz = st->lx * st->ly - 2.6666667f * st->lz;
            st->lx += dx * h;
            st->ly += dy * h;
            st->lz += dz * h;
        }
        if (i >= 64u) sap_lorenz_push(st);
    }
    st->last_mode = 0xFFu;
}

/* Musical readout helpers shared between DSP and UI */
static inline float sap_latex_ms(float k0) { float u = fm_clampf(k0, 0.0f, 1.0f); return 0.6f + u * (2.4f + 23.0f * u * u); }
static inline float sap_wound_hz(float k0) { return 75.0f * fm_exp2f(fm_clampf(k0, 0.0f, 1.0f) * 5.58f); }
static inline float sap_wound_rate_hz(float k3) { return 0.25f * fm_exp2f(fm_clampf(k3, 0.0f, 1.0f) * 9.5f); }
static inline float sap_cone_hz(float k0) { return fm_exp2f(fm_clampf(k0, 0.0f, 1.0f) * 9.6f); }
static inline float sap_slice_speed(float k0) { float u = fm_clampf(k0, 0.0f, 1.0f); return 0.35f + u * u * 18.0f; }
static inline float sap_slice_ms(float k1) { return 1.5f + fm_clampf(k1, 0.0f, 1.0f) * 14.0f; }
static inline float sap_burl_shift_hz(float k0)
{
    float s = (fm_clampf(k0, 0.0f, 1.0f) - 0.5f) * 2.0f;
    float a = fm_fabsf(s);
    if (a < 0.01f) return 0.0f;
    /* 90^a - 1 = 2^(a * log2(90)) - 1, log2(90) = 6.491853f */
    {
        float mag = fm_exp2f(a * 6.491853f) - 1.0f;
        return s >= 0.0f ? mag : -mag;
    }
}

/* 0 LATEX: Warm Elastic Self-PM / Cross-FM Through-Zero Tape Flanger */
static SAP_NOINLINE SAP_MINSIZE void sap_proc_latex(sap_state_t *__restrict st,
                                                    const float *__restrict in_l, const float *__restrict in_r,
                                                    float *__restrict wet_l, float *__restrict wet_r, uint32_t n,
                                                    float k0, float k1, float k2, float k3)
{
    float target_base = sap_latex_ms(k0) * 44.1f;
    float cur_base = st->a_l < 1.0f ? target_base : st->a_l;
    float pm_s = k1 * (0.35f + 0.65f * k1);
    float cross_amt = (k2 - 0.5f) * 2.0f;
    float abs_x = fm_fabsf(cross_amt);
    float x_s = abs_x * (0.40f + 0.60f * abs_x);
    float x_sgn = cross_amt >= 0.0f ? 1.0f : -1.0f;
    /* Net small-signal loop gain reaches ~0.988 at +/-100% X-FM: huge singing resonant tails without stuck runaway */
    float fb = cross_amt * 1.06f;
    float u_damp = 1.0f - k3;
    /* 2-pole warm BBD/tape tone LP on BOTH delayed output & feedback (~6.0 kHz @ 0% -> ~1.7 kHz @ 50% -> ~380 Hz @ 100%) */
    float c_lp = 0.050f + 0.450f * u_damp * u_damp;
    /* Warm band-limited modulator LP (~330 Hz .. ~1.05 kHz) keeps wild audio-rate PM/FM organic & alias-free */
    float mod_c = 0.045f + 0.095f * u_damp;
    float in_drv = 1.0f + k1 * 1.45f + abs_x * 0.85f;
    /* Through-zero LFO: 0.20..0.75 Hz lush tape flange at low SELF-PM, up to 3.8 Hz elastic wobble when pushed */
    float dph = FM_TWO_PI * (0.20f + k0 * 0.55f + k1 * k1 * 3.05f) * (1.0f / 44100.0f);
    float rc, rs;
    float pc = st->ph_c, ps = st->ph_s;
    float env = st->env;
    float norm = 1.0f;
    float y_l = st->y_l, y_r = st->y_r;
    float lp1_l = st->lp_l, lp1_r = st->lp_r;
    float lp2_l = st->z_l[2], lp2_r = st->z_r[2];
    float mod1 = st->mod_lp, mod2 = st->z_l[0];
    float xf_l = st->z_l[1], xf_r = st->z_r[1];
    float ref_lp1 = st->z_l[3], ref_lp2 = st->z_r[3];
    float *__restrict bl = st->buf_l;
    float *__restrict br = st->buf_r;
    float *__restrict rb = st->ref_buf;
    uint32_t w = st->w, i;

    sap_small_sincos(dph, &rc, &rs);
    for (i = 0; i < n; i++) {
        float xl = in_l[i], xr = in_r[i];
        float xm = 0.5f * (xl + xr);
        float ax = 0.25f * (fm_fabsf(xl) + fm_fabsf(xr) + fm_fabsf(y_l) + fm_fabsf(y_r));
        float nc = pc * rc - ps * rs;
        float ns = ps * rc + pc * rs;
        float slow, stretch, pm_depth, xfm_depth, off_l, off_r;
        float lo_lim, hi_lim, d_l, d_r, tap_l, tap_r, ref_raw, out_l, out_r;
        pc = nc; ps = ns;

        cur_base += 0.004f * (target_base - cur_base);
        env += (ax > env ? 0.015f : 0.0005f) * (ax - env);
        if ((i & 15u) == 0u) norm = sap_rsqrt1(0.030f + env * env * 2.2f);

        mod1 += mod_c * (xm * norm - mod1);
        mod2 += mod_c * (mod1 - mod2);
        xf_l += mod_c * (y_l * norm - xf_l);
        xf_r += mod_c * (y_r * norm - xf_r);

        slow = ps * cur_base * (0.72f + 0.28f * k1);
        stretch = k1 * k1 * env * (95.0f + cur_base * 0.80f);
        pm_depth = pm_s * (260.0f + cur_base * 1.45f);
        xfm_depth = x_s * (300.0f + cur_base * 1.35f);

        off_l =  slow + stretch + pm_depth * mod2 + x_sgn * xfm_depth * xf_r;
        off_r = -slow + stretch + pm_depth * mod2 - x_sgn * xfm_depth * xf_l;

        lo_lim = cur_base - 2.5f;
        hi_lim = (float)(SAP_BUF_LEN - 8u) - cur_base;
        d_l = cur_base + sap_soft_off(off_l, lo_lim, hi_lim);
        d_r = cur_base + sap_soft_off(off_r, lo_lim, hi_lim);

        rb[w & SAP_REF_MASK] = xm;
        bl[w] = sap_warm_sat(xl * in_drv + fb * y_l);
        br[w] = sap_warm_sat(xr * in_drv + fb * y_r);

        tap_l = sap_read_delay_cubic(bl, SAP_BUF_MASK, w, d_l);
        tap_r = sap_read_delay_cubic(br, SAP_BUF_MASK, w, d_r);
        ref_raw = sap_read_lin_raw(rb, SAP_REF_MASK, w & SAP_REF_MASK, cur_base);

        lp1_l += c_lp * (tap_l - lp1_l);
        lp2_l += c_lp * (lp1_l - lp2_l);
        lp1_r += c_lp * (tap_r - lp1_r);
        lp2_r += c_lp * (lp1_r - lp2_r);
        ref_lp1 += c_lp * (ref_raw - ref_lp1);
        ref_lp2 += c_lp * (ref_lp1 - ref_lp2);
        y_l = lp2_l;
        y_r = lp2_r;

        out_l = ref_lp2 * 0.90f - lp2_l * 0.965f;
        out_r = ref_lp2 * 0.90f - lp2_r * 0.965f;
        wet_l[i] = sap_warm_sat(out_l) * 1.07f;
        wet_r[i] = sap_warm_sat(out_r) * 1.07f;
        w = (w + 1u) & SAP_BUF_MASK;
    }
    sap_renorm(&pc, &ps);
    st->ph_c = pc; st->ph_s = ps;
    st->a_l = cur_base; st->env = env;
    st->w = w; st->y_l = y_l; st->y_r = y_r;
    st->lp_l = lp1_l; st->lp_r = lp1_r;
    st->z_l[2] = lp2_l; st->z_r[2] = lp2_r;
    st->mod_lp = mod1; st->z_l[0] = mod2;
    st->z_l[1] = xf_l; st->z_r[1] = xf_r;
    st->z_l[3] = ref_lp1; st->z_r[3] = ref_lp2;
}

/* 1 WOUND: Ghost-Multiply Resonant Formant Phaser (dry + AP/SVF -> dry * AP/SVF) */
static SAP_NOINLINE SAP_MINSIZE void sap_proc_wound(sap_state_t *__restrict st,
                                                    const float *__restrict in_l, const float *__restrict in_r,
                                                    float *__restrict wet_l, float *__restrict wet_r, uint32_t n,
                                                    float k0, float k1, float k2, float k3)
{
    float base_hz = sap_wound_hz(k0);
    float morph = k1;
    int do_add = morph < 0.998f;
    int do_mul = morph > 0.002f;
    float reso = (k2 - 0.5f) * 2.0f;
    float abs_r = fm_fabsf(reso);
    /* High resonant feedback (~0.90 net loop gain): fierce singing resonance without stuck runaway on silence */
    float fb = reso * 0.97f;
    float q_inv = 0.56f - abs_r * 0.47f; /* Q sweeps 1.8 -> 11.1 right at CENTER */
    /* +RESO focuses feedback at CENTER (0 deg); -RESO feeds full AP to ring the hollow -180 deg notches */
    float bp_fb_w = reso > 0.0f ? (0.55f * abs_r) : 0.0f;
    /* HF makeup tilt keeps high CENTER formants vivid even on dark bass/saw inputs */
    float bp_out_g = (0.34f + 0.66f * q_inv) * (1.0f + k0 * 2.15f) * (1.0f + 0.90f * abs_r);
    float ap_out_g = 0.22f * (1.0f - 0.65f * abs_r);
    float dry_comb = (reso < 0.0f ? -0.22f : 0.22f) * (1.0f - 0.55f * abs_r);
    float dph = FM_TWO_PI * sap_wound_rate_hz(k3) * (1.0f / 44100.0f);
    float rc = fm_cosf(dph), rs = fm_sinf(dph);
    float pc = st->ph_c, ps = st->ph_s;
    float fb_l = st->y_l, fb_r = st->y_r, env = st->env;
    float a_l = st->a_l, a_r = st->a_r;
    float *__restrict zl = st->z_l, *__restrict zr = st->z_r;
    float sv_lp_l = zl[8], sv_bp_l = zl[9];
    float sv_lp_r = zr[8], sv_bp_r = zr[9];
    float f_l = 0.1f, f_r = 0.1f;
    float norm_g = 3.2f;
    uint32_t i;

    for (i = 0; i < n; i++) {
        float xl = in_l[i], xr = in_r[i];
        float ax = 0.5f * (fm_fabsf(xl) + fm_fabsf(xr));
        float nc = pc * rc - ps * rs;
        float ns = ps * rc + pc * rs;
        float u_l, u_r, bp_u_l, bp_u_r, form_l, form_r;
        int s;
        pc = nc; ps = ns;
        env += (ax > env ? 0.012f : 0.0006f) * (ax - env);

        if ((i & 15u) == 0u) {
            sap_wound_ap_svf(base_hz * fm_exp2f(0.60f * ps), &a_l, &f_l);
            sap_wound_ap_svf(base_hz * 1.16f * fm_exp2f(0.60f * pc), &a_r, &f_r);
            norm_g = 3.6f / (0.12f + env * 1.5f);
        }
        u_l = sap_warm_sat(xl + fb * fb_l);
        u_r = sap_warm_sat(xr + fb * fb_r);
        for (s = 0; s < 8; s++) {
            float yl = a_l * u_l + zl[s];
            zl[s] = u_l - a_l * yl;
            u_l = yl;
            {
                float yr = a_r * u_r + zr[s];
                zr[s] = u_r - a_r * yr;
                u_r = yr;
            }
        }
        /* CENTER-locked 2-pole SVF resonant formant (in phase with 8x AP at fl/fr) */
        sv_bp_l += f_l * (u_l - sv_lp_l - q_inv * sv_bp_l);
        sv_lp_l += f_l * sv_bp_l;
        sv_bp_r += f_r * (u_r - sv_lp_r - q_inv * sv_bp_r);
        sv_lp_r += f_r * sv_bp_r;
        bp_u_l = sv_bp_l * q_inv;
        bp_u_r = sv_bp_r * q_inv;

        fb_l = u_l * (1.0f - bp_fb_w) + bp_u_l * bp_fb_w;
        fb_r = u_r * (1.0f - bp_fb_w) + bp_u_r * bp_fb_w;

        form_l = u_l * ap_out_g + sv_bp_l * bp_out_g;
        form_r = u_r * ap_out_g + sv_bp_r * bp_out_g;

        {
            float add_l = do_add ? sap_warm_sat(xl * dry_comb + form_l * 0.90f) : 0.0f;
            float add_r = do_add ? sap_warm_sat(xr * dry_comb + form_r * 0.90f) : 0.0f;
            float mul_l = do_mul ? sap_warm_sat(xl * form_l * norm_g) : 0.0f;
            float mul_r = do_mul ? sap_warm_sat(xr * form_r * norm_g) : 0.0f;
            wet_l[i] = (add_l + (mul_l - add_l) * morph) * 1.07f;
            wet_r[i] = (add_r + (mul_r - add_r) * morph) * 1.07f;
        }
    }
    sap_renorm(&pc, &ps);
    st->ph_c = pc; st->ph_s = ps;
    st->y_l = fb_l; st->y_r = fb_r; st->env = env; st->a_l = a_l; st->a_r = a_r;
    zl[8] = sv_lp_l; zl[9] = sv_bp_l;
    zr[8] = sv_lp_r; zr[9] = sv_bp_r;
}

/* 2 CONE: Kleimola Audio-Rate All-Pass FM (12-stage quadrature sine / stepped S&H) */
static SAP_NOINLINE SAP_MINSIZE void sap_proc_cone(sap_state_t *__restrict st,
                                                   const float *__restrict in_l, const float *__restrict in_r,
                                                   float *__restrict wet_l, float *__restrict wet_r, uint32_t n,
                                                   float k0, float k1, float k2, float k3)
{
    float mod_hz = sap_cone_hz(k0);
    float dph_f = mod_hz * (1.0f / 44100.0f);
    float dph = FM_TWO_PI * dph_f;
    float rc = fm_cosf(dph), rs = fm_sinf(dph);
    float pc = st->ph_c, ps = st->ph_s, pf = st->ph_frac;
    float sh_l = st->sh_l, sh_r = st->sh_r;
    float fb_l = st->y_l, fb_r = st->y_r;
    float *__restrict zl = st->z_l, *__restrict zr = st->z_r;
    float idx = k1 * 0.98f;
    float bias = (k2 - 0.5f) * 1.40f;
    int is_sh = k3 > 0.58f;
    float fb = !is_sh ? (0.35f + k3 * 1.0f) : -(0.35f + (k3 - 0.58f) * 1.25f);
    float dry_sign = fb < 0.0f ? -0.45f : 0.45f;
    uint32_t i;

    for (i = 0; i < n; i++) {
        float xl = in_l[i], xr = in_r[i];
        float nc = pc * rc - ps * rs;
        float ns = ps * rc + pc * rs;
        float ml, mr, sl, sr, al, ar, u_l, u_r;
        int s;
        pc = nc; ps = ns;
        pf += dph_f;
        if (pf >= 1.0f) {
            pf -= 1.0f;
            sh_l = sap_rand(&st->rng);
            sh_r = sap_rand(&st->rng);
        }
        ml = is_sh ? (ps * 0.20f + sh_l * 0.80f) : ps;
        mr = is_sh ? (pc * 0.20f + sh_r * 0.80f) : pc;
        /* Perceptual cubic warp centers BIAS=0% at ~1.7 kHz (a=-0.78) and sweeps ~125 Hz..18.5 kHz continuously */
        sl = 0.5f + 0.5f * (bias + idx * ml);
        sr = 0.5f + 0.5f * (bias + idx * mr);
        if (sl < 0.0f) sl = 0.0f; else if (sl > 1.0f) sl = 1.0f;
        if (sr < 0.0f) sr = 0.0f; else if (sr > 1.0f) sr = 1.0f;
        al = -0.982f + 1.61f * sl * sl * sl;
        ar = -0.982f + 1.61f * sr * sr * sr;

        u_l = sap_tanh(xl + fb * fb_l * 0.82f);
        u_r = sap_tanh(xr + fb * fb_r * 0.82f);
        for (s = 0; s < SAP_AP_STAGES; s++) {
            float yl = al * u_l + zl[s];
            float tl = u_l - al * yl;
            if (tl > 3.0f) tl = 3.0f; else if (tl < -3.0f) tl = -3.0f;
            zl[s] = tl;
            u_l = yl;
            {
                float yr = ar * u_r + zr[s];
                float tr = u_r - ar * yr;
                if (tr > 3.0f) tr = 3.0f; else if (tr < -3.0f) tr = -3.0f;
                zr[s] = tr;
                u_r = yr;
            }
        }
        fb_l = u_l; fb_r = u_r;
        wet_l[i] = (u_l * 0.88f + xl * dry_sign) * 0.82f;
        wet_r[i] = (u_r * 0.88f + xr * dry_sign) * 0.82f;
    }
    sap_renorm(&pc, &ps);
    st->ph_c = pc; st->ph_s = ps;
    st->ph_frac = pf; st->sh_l = sh_l; st->sh_r = sh_r;
    st->y_l = fb_l; st->y_r = fb_r;
}

/* 3 SLICE: Starved-BBD Lorenz Chaos Swarm (writes live Lorenz trail for stump veins) */
static SAP_NOINLINE SAP_MINSIZE void sap_proc_slice(sap_state_t *__restrict st,
                                                    const float *__restrict in_l, const float *__restrict in_r,
                                                    float *__restrict wet_l, float *__restrict wet_r, uint32_t n,
                                                    float k0, float k1, float k2, float k3)
{
    float dt4 = sap_slice_speed(k0) * (4.0f / 44100.0f);
    float depth_samp = sap_slice_ms(k1) * 44.1f;
    float starve = k2;
    float fb_sput = k3;
    float clk_base = 1.0f - starve * 0.91f;
    float lpf_g = 0.14f + (1.0f - starve) * 0.35f;
    float in_drv = 1.0f + starve * 1.45f;
    float sput_amt = fb_sput * fb_sput * 0.72f;
    float lx = st->lx, ly = st->ly, lz = st->lz;
    float clk_l = st->clk_l, clk_r = st->clk_r, hold_l = st->hold_l, hold_r = st->hold_r;
    float lp_l = st->lp_l, lp_r = st->lp_r, fb_l = st->y_l, fb_r = st->y_r;
    float *__restrict bl = st->buf_l, *__restrict br = st->buf_r;
    float d1l = 352.8f, d2l = 705.6f, d1r = 418.95f, d2r = 815.85f;
    float c_inc_l = clk_base, c_inc_r = clk_base, sput = 1.0f;
    uint32_t w = st->w, i;
    uint16_t lor_div = st->lor_div;

    for (i = 0; i < n; i++) {
        float xl = in_l[i], xr = in_r[i];
        float il, ir, tap_l, tap_r;
        /* Lorenz ODE (dt4 <= 0.00166) and modulation taps step at 11.025 kHz (every 4 samples) */
        if ((i & 3u) == 0u) {
            float dx = 10.0f * (ly - lx);
            float dy = lx * (28.0f - lz) - ly;
            float dz = lx * ly - 2.6666667f * lz;
            float nx, ny, nz;
            lx += dx * dt4; ly += dy * dt4; lz += dz * dt4;
            if (lx > 45.0f || lx < -45.0f || lz > 65.0f || lz < 0.0f) { lx = 0.1f; ly = 0.0f; lz = 20.0f; }
            lor_div += 4u;
            if (lor_div >= 256u) {
                lor_div = 0u;
                st->lx = lx; st->lz = lz;
                sap_lorenz_push(st);
            }
            nx = lx * 0.05f; if (nx < -1.0f) nx = -1.0f; else if (nx > 1.0f) nx = 1.0f;
            ny = ly * 0.04f; if (ny < -1.0f) ny = -1.0f; else if (ny > 1.0f) ny = 1.0f;
            nz = (lz - 25.0f) * 0.05f; if (nz < -1.0f) nz = -1.0f; else if (nz > 1.0f) nz = 1.0f;
            c_inc_l = clk_base * (1.0f - 0.35f * nx);
            if (c_inc_l < 0.05f) c_inc_l = 0.05f; else if (c_inc_l > 1.0f) c_inc_l = 1.0f;
            c_inc_r = clk_base * (1.0f - 0.35f * ny);
            if (c_inc_r < 0.05f) c_inc_r = 0.05f; else if (c_inc_r > 1.0f) c_inc_r = 1.0f;
            d1l = 352.8f + depth_samp * (0.5f + 0.5f * nx);
            d2l = 705.6f + depth_samp * (0.5f + 0.5f * nz);
            d1r = 418.95f + depth_samp * (0.5f + 0.5f * ny);
            d2r = 815.85f + depth_samp * (0.5f - 0.5f * nz);
            sput = 1.0f - sput_amt * (nz > 0.0f ? nz : 0.0f);
        }

        il = sap_tanh((xl + fb_l * fb_sput * 0.65f) * in_drv);
        ir = sap_tanh((xr + fb_r * fb_sput * 0.65f) * in_drv);

        clk_l += c_inc_l;
        if (clk_l >= 1.0f) { clk_l -= 1.0f; hold_l = il; }
        clk_r += c_inc_r;
        if (clk_r >= 1.0f) { clk_r -= 1.0f; hold_r = ir; }

        bl[w] = hold_l;
        br[w] = hold_r;

        tap_l = 0.60f * sap_read_lin_raw(bl, SAP_BUF_MASK, w, d1l)
              + 0.45f * sap_read_lin_raw(bl, SAP_BUF_MASK, w, d2l);
        tap_r = 0.60f * sap_read_lin_raw(br, SAP_BUF_MASK, w, d1r)
              + 0.45f * sap_read_lin_raw(br, SAP_BUF_MASK, w, d2r);

        lp_l += lpf_g * (tap_l - lp_l);
        lp_r += lpf_g * (tap_r - lp_r);

        fb_l = lp_r * sput;
        fb_r = lp_l * sput;

        wet_l[i] = lp_l * sput * 1.12f;
        wet_r[i] = lp_r * sput * 1.12f;
        w = (w + 1u) & SAP_BUF_MASK;
    }
    st->lx = lx; st->ly = ly; st->lz = lz;
    st->clk_l = clk_l; st->clk_r = clk_r; st->hold_l = hold_l; st->hold_r = hold_r;
    st->lp_l = lp_l; st->lp_r = lp_r; st->y_l = fb_l; st->y_r = fb_r;
    st->w = w; st->lor_div = lor_div;
}

/* 4 BURL: Whirlpool Feber Mashup (env-bent counter-rotating Hilbert SSB + wavefold <-> L*R x-ring) */
static SAP_NOINLINE SAP_MINSIZE void sap_proc_burl(sap_state_t *__restrict st,
                                                   const float *__restrict in_l, const float *__restrict in_r,
                                                   float *__restrict wet_l, float *__restrict wet_r, uint32_t n,
                                                   float k0, float k1, float k2, float k3)
{
    float base_shift = sap_burl_shift_hz(k0);
    float fb_amt = (k1 - 0.5f) * 1.68f;
    float morph = k2;
    int hi_morph = morph >= 0.5f;
    float morph_u = hi_morph ? (morph - 0.5f) * 2.0f : morph * 2.0f;
    int need_fold = hi_morph || morph_u > 0.002f;
    float whip = (k3 - 0.5f) * 2.0f;
    float abs_whip = fm_fabsf(whip);
    float fold_drv = 1.0f + morph * 3.5f;
    float lp_l = st->lp_l, lp_r = st->lp_r, env = st->env, env_slow = st->a_l;
    float whip_vis = st->a_r;
    float *__restrict bl = st->buf_l, *__restrict br = st->buf_r;
    uint32_t w = st->w, i;
    float c_l = st->burl_cl, s_l = st->burl_sl;
    float c_r = st->burl_cr, s_r = st->burl_sr;
    float rc_l = 1.0f, rs_l = 0.0f, rc_r = 1.0f, rs_r = 0.0f;
    float norm = 2.0f, fold_eff = fold_drv;

    for (i = 0; i < n; i++) {
        float xl = in_l[i], xr = in_r[i];
        float ax = 0.5f * (fm_fabsf(xl) + fm_fabsf(xr));
        float il, ql, ir, qr, ssb_l, ssb_r, proc_l, proc_r;
        env += (ax > env ? 0.025f : 0.00045f) * (ax - env);
        env_slow += (env > env_slow ? 0.00024f : 0.00018f) * (env - env_slow);

        if ((i & 15u) == 0u) {
            float env_n = fm_clampf(env * 3.4f, 0.0f, 1.5f);
            float snap = fm_clampf((env - env_slow) * 7.5f, -0.8f, 1.5f);
            /* Explosive bullwhip frequency-shift swoop on note attacks + recoil as env_slow catches up */
            float whip_hz = whip * (165.0f * env_n + 420.0f * snap);
            float dyn_shift = fm_clampf(base_shift + whip_hz, -600.0f, 600.0f);
            float dpl = FM_TWO_PI * dyn_shift * (1.0f / 44100.0f);
            float r_mul = -(1.07f + 0.30f * abs_whip * env_n);
            sap_small_sincos(dpl, &rc_l, &rs_l);
            sap_small_sincos(dpl * r_mul, &rc_r, &rs_r);
            norm = 2.0f / (0.20f + env * 1.4f);
            fold_eff = fold_drv + abs_whip * (snap > 0.0f ? snap : 0.0f) * 1.6f;
            whip_vis = fm_clampf(whip * (0.40f * env_n + 0.85f * snap), -1.5f, 1.5f);
        }
        {
            float ncl = c_l * rc_l - s_l * rs_l, nsl = s_l * rc_l + c_l * rs_l;
            float ncr = c_r * rc_r - s_r * rs_r, nsr = s_r * rc_r + c_r * rs_r;
            c_l = ncl; s_l = nsl; c_r = ncr; s_r = nsr;
        }

        sap_hilb_step(&st->hl, xl + fb_amt * lp_l, &il, &ql);
        sap_hilb_step(&st->hr, xr + fb_amt * lp_r, &ir, &qr);

        ssb_l = il * c_l + ql * s_l;
        ssb_r = ir * c_r + qr * s_r;

        if (!need_fold) {
            proc_l = ssb_l;
            proc_r = ssb_r;
        } else {
            float fold_l = sap_fold_tri(ssb_l * fold_eff);
            float fold_r = sap_fold_tri(ssb_r * fold_eff);
            if (!hi_morph) {
                proc_l = ssb_l + (fold_l - ssb_l) * morph_u;
                proc_r = ssb_r + (fold_r - ssb_r) * morph_u;
            } else {
                float xrm_l = sap_tanh((ssb_l * ssb_r * norm) + ssb_l * 0.45f);
                float xrm_r = sap_tanh((ssb_r * (xr - ssb_l) * norm) + ssb_r * 0.45f);
                proc_l = fold_l + (xrm_l - fold_l) * morph_u;
                proc_r = fold_r + (xrm_r - fold_r) * morph_u;
            }
        }

        bl[w] = proc_l;
        br[w] = proc_r;
        lp_l += 0.35f * (bl[(w - 320u) & SAP_BUF_MASK] - lp_l);
        lp_r += 0.35f * (br[(w - 415u) & SAP_BUF_MASK] - lp_r);

        wet_l[i] = proc_l * 0.88f;
        wet_r[i] = proc_r * 0.88f;
        w = (w + 1u) & SAP_BUF_MASK;
    }
    sap_renorm(&c_l, &s_l);
    sap_renorm(&c_r, &s_r);
    st->burl_cl = c_l; st->burl_sl = s_l;
    st->burl_cr = c_r; st->burl_sr = s_r;
    st->lp_l = lp_l; st->lp_r = lp_r; st->env = env; st->a_l = env_slow; st->a_r = whip_vis; st->w = w;
}

static SAP_NOINLINE SAP_MINSIZE void sap_process_chunk(sap_state_t *__restrict st, uint8_t mode,
                                                       const float *__restrict in_l, const float *__restrict in_r,
                                                       float *__restrict wet_l, float *__restrict wet_r, uint32_t n,
                                                       float k0, float k1, float k2, float k3)
{
    uint32_t i;
    float dx0, dy0, dx1, dy1;
    if (!in_r) in_r = in_l;
    if (mode > 4u) mode = 0u;
    if (mode != st->last_mode) {
        sap_clear_filters(st);
        st->last_mode = mode;
    }
    switch (mode) {
    case 0: sap_proc_latex(st, in_l, in_r, wet_l, wet_r, n, k0, k1, k2, k3); break;
    case 1: sap_proc_wound(st, in_l, in_r, wet_l, wet_r, n, k0, k1, k2, k3); break;
    case 2: sap_proc_cone(st, in_l, in_r, wet_l, wet_r, n, k0, k1, k2, k3); break;
    case 3: sap_proc_slice(st, in_l, in_r, wet_l, wet_r, n, k0, k1, k2, k3); break;
    default: sap_proc_burl(st, in_l, in_r, wet_l, wet_r, n, k0, k1, k2, k3); break;
    }
    dx0 = st->dc_x[0]; dy0 = st->dc_y[0];
    dx1 = st->dc_x[1]; dy1 = st->dc_y[1];
    for (i = 0; i < n; i++) {
        float il = wet_l[i], ir = wet_r[i];
        float nl = il - dx0 + 0.996f * dy0;
        float nr = ir - dx1 + 0.996f * dy1;
        dx0 = il; dy0 = nl;
        dx1 = ir; dy1 = nr;
        wet_l[i] = sap_tanh(nl);
        wet_r[i] = sap_tanh(nr);
    }
    st->dc_x[0] = dx0; st->dc_y[0] = dy0;
    st->dc_x[1] = dx1; st->dc_y[1] = dy1;
}
