/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* Live animated 240x154 visualizations for all 24 Plaity (Mutable Instruments Plaits) engines on SCR_SEL.
 * Included from crescent/app.c after canvas primitives (cv_pset, cv_rect, cv_line), colors.h, logo_data.h,
 * and sel_osc_k_now() are defined.
 *
 * Palette: pure black ground, warm cream (CR_WHITE), Digitakt yellow (CR_YELLOW / CR_YELLOW_DIM), greys,
 * with soft mint (CR_GREEN / CR_GREEN_DIM) strictly as a light highlight.
 * Strict single-precision float only (no double literals/calls — FM-1 FPU invariant). */
#pragma once

#define PV_W   240
#define PV_H   150
#define PV_Y0  26
#define PV_CX  120.0f
#define PV_CY  75.0f

#define PV_BG   C_BLACK
#define PV_Y    FL_ORANGE
#define PV_YD   FL_ORANGE_DIM
#define PV_YF   RGB(48, 20, 0)
#define PV_G    FL_YELLOW
#define PV_GD   FL_YELLOW_DIM
#define PV_GF   RGB(46, 38, 10)
#define PV_W_C  FL_WHITE
#define PV_GR   C_GRAY
#define PV_D    C_DIM
#define PV_L    C_LINE
#define PV_FILL RGB(22, 12, 4)
#define PV_RAY  RGB(24, 14, 4)

#if defined(__GNUC__) || defined(__clang__)
#define PV_NOINLINE __attribute__((noinline)) APP_MINSIZE
#else
#define PV_NOINLINE APP_MINSIZE
#endif

typedef struct {
    float k1, k2, k3, k4;
    float t, hit, age, note;
    uint32_t atk;
    float tk[3]; /* integrated phase: integral(k[j] dt) so turning speed knobs never phase-jumps */
} pv_ctx_t;

/* Direct fastmath.h mappings (-Oz already outlines shared fastmath helpers cleanly) */
#define pv_sin   fm_sinf
#define pv_cos   fm_cosf
#define pv_exp   fm_expf
#define pv_pow   fm_powf
#define pv_sqrt  fm_sqrtf
#define pv_floor fm_floorf
static PV_NOINLINE float pv_lerp(float a, float b, float u) { return a + (b - a) * u; }
static PV_NOINLINE float pv_frac(float x) { return x - pv_floor(x); }
static PV_NOINLINE int32_t pv_irnd(float x) { return (int32_t)pv_floor(x + 0.5f); }
static PV_NOINLINE float pv_smoothstep(float a, float b, float x)
{
    float u = fm_clampf((x - a) / (b - a), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

static PV_NOINLINE float pv_hash(int32_t n)
{
    uint32_t x = (uint32_t)n * 2654435761u;
    x ^= x >> 16;
    x *= 2246822519u;
    x ^= x >> 13;
    return (float)(x & 0xFFFFu) * (1.0f / 65536.0f);
}

/* Native Flare right-hand viewport mapping (uniform 1:1 aspect ratio, zero box-filter pixelation!):
 * Maps Crescent [0..240] x [0..154] cleanly into x=[64..234], y=[44..154] centered at (149, 99). */
#define PV_VP_X0   64.0f
#define PV_VP_Y0   44.4583f
#define PV_VP_S    (170.0f / 240.0f)
#define PV_VP_XMIN 62
#define PV_VP_XMAX 238
#define PV_VP_CY0  27
#define PV_VP_CY1  168
static uint8_t pv_vp_on = 1u; /* 1 = scale Crescent coords natively; 0 = raw screen coords (pv_snare) */
static uint8_t pv_aa_on;

static inline float pv_txf(float x) { return pv_vp_on ? (PV_VP_X0 + x * PV_VP_S) : x; }
static inline float pv_tyf(float y) { return pv_vp_on ? (PV_VP_Y0 + y * PV_VP_S) : ((float)PV_Y0 + y); }

/* Clipped drawing primitives in local [0..239] x [0..153] coordinates */
static PV_NOINLINE void pv_pset(int32_t x, int32_t y, uint16_t c)
{
    if ((uint32_t)x >= (uint32_t)PV_W || (uint32_t)y >= (uint32_t)PV_H) return;
    if (pv_vp_on) {
        int32_t sx = pv_irnd(PV_VP_X0 + (float)x * PV_VP_S);
        int32_t sy = pv_irnd(PV_VP_Y0 + (float)y * PV_VP_S);
        if (sx >= PV_VP_XMIN && sx < PV_VP_XMAX && sy >= PV_VP_CY0 && sy < PV_VP_CY1)
            cv_pset(sx, sy, c);
        return;
    }
    cv_pset(x, PV_Y0 + y, c);
}

static PV_NOINLINE void pv_psetf(float x, float y, uint16_t c)
{
    if (pv_vp_on) {
        if (x < 0.0f || x >= (float)PV_W || y < 0.0f || y >= (float)PV_H) return;
        int32_t sx = pv_irnd(PV_VP_X0 + x * PV_VP_S);
        int32_t sy = pv_irnd(PV_VP_Y0 + y * PV_VP_S);
        if (sx >= PV_VP_XMIN && sx < PV_VP_XMAX && sy >= PV_VP_CY0 && sy < PV_VP_CY1)
            cv_pset(sx, sy, c);
        return;
    }
    pv_pset(pv_irnd(x), pv_irnd(y), c);
}

static PV_NOINLINE void pv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    int32_t x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > PV_W) x1 = PV_W;
    if (y1 > PV_H) y1 = PV_H;
    if (x1 <= x || y1 <= y) return;
    if (pv_vp_on) {
        int32_t sx0 = pv_irnd(PV_VP_X0 + (float)x * PV_VP_S);
        int32_t sx1 = pv_irnd(PV_VP_X0 + (float)x1 * PV_VP_S);
        int32_t sy0 = pv_irnd(PV_VP_Y0 + (float)y * PV_VP_S);
        int32_t sy1 = pv_irnd(PV_VP_Y0 + (float)y1 * PV_VP_S);
        if (sx1 <= sx0) sx1 = sx0 + 1;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sx0 < PV_VP_XMIN) sx0 = PV_VP_XMIN;
        if (sx1 > PV_VP_XMAX) sx1 = PV_VP_XMAX;
        if (sy0 < PV_VP_CY0)  sy0 = PV_VP_CY0;
        if (sy1 > PV_VP_CY1)  sy1 = PV_VP_CY1;
        if (sx1 > sx0 && sy1 > sy0) cv_rect(sx0, sy0, sx1 - sx0, sy1 - sy0, c);
        return;
    }
    cv_rect(x, PV_Y0 + y, x1 - x, y1 - y, c);
}

static PV_NOINLINE void pv_line_scr(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                    uint16_t c, int dash, int32_t xmin, int32_t xmax, int32_t ymin, int32_t ymax)
{
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int32_t dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int32_t sx = x0 < x1 ? 1 : -1;
    int32_t sy = y0 < y1 ? 1 : -1;
    int32_t err = dx - dy, step = 0;
    for (;;) {
        if ((!dash || (step % 5) < 2) && x0 >= xmin && x0 < xmax && y0 >= ymin && y0 < ymax)
            cv_pset(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        {
            int32_t e2 = err * 2;
            if (e2 > -dy) { err -= dy; x0 += sx; }
            if (e2 < dx)  { err += dx; y0 += sy; }
        }
        step++;
    }
}

static PV_NOINLINE void pv_line_ex(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c, int dash)
{
    if (!dash && pv_aa_on && c != PV_BG) {
        cv_line_aa_clip(pv_txf((float)x0), pv_tyf((float)y0), pv_txf((float)x1), pv_tyf((float)y1),
                        c, 1, pv_vp_on ? PV_VP_CY0 : PV_Y0, pv_vp_on ? PV_VP_CY1 : (PV_Y0 + PV_H));
        return;
    }
    if (pv_vp_on) {
        pv_line_scr(pv_irnd(PV_VP_X0 + (float)x0 * PV_VP_S), pv_irnd(PV_VP_Y0 + (float)y0 * PV_VP_S),
                    pv_irnd(PV_VP_X0 + (float)x1 * PV_VP_S), pv_irnd(PV_VP_Y0 + (float)y1 * PV_VP_S),
                    c, dash, PV_VP_XMIN, PV_VP_XMAX, PV_VP_CY0, PV_VP_CY1);
        return;
    }
    pv_line_scr(x0, PV_Y0 + y0, x1, PV_Y0 + y1, c, dash, 0, PV_W, PV_Y0, PV_Y0 + PV_H);
}

static PV_NOINLINE void pv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    pv_line_ex(x0, y0, x1, y1, c, 0);
}

static PV_NOINLINE void pv_linef(float x0, float y0, float x1, float y1, uint16_t c)
{
    float sx0 = pv_txf(x0), sy0 = pv_tyf(y0), sx1 = pv_txf(x1), sy1 = pv_tyf(y1);
    if (pv_aa_on && c != PV_BG) {
        cv_line_aa_clip(sx0, sy0, sx1, sy1, c, 1,
                        pv_vp_on ? PV_VP_CY0 : PV_Y0, pv_vp_on ? PV_VP_CY1 : (PV_Y0 + PV_H));
        return;
    }
    pv_line_scr(pv_irnd(sx0), pv_irnd(sy0), pv_irnd(sx1), pv_irnd(sy1), c, 0,
                pv_vp_on ? PV_VP_XMIN : 0, pv_vp_on ? PV_VP_XMAX : PV_W,
                pv_vp_on ? PV_VP_CY0 : PV_Y0, pv_vp_on ? PV_VP_CY1 : (PV_Y0 + PV_H));
}

static PV_NOINLINE void pv_dlinef(float x0, float y0, float x1, float y1, uint16_t c)
{
    pv_line_scr(pv_irnd(pv_txf(x0)), pv_irnd(pv_tyf(y0)), pv_irnd(pv_txf(x1)), pv_irnd(pv_tyf(y1)), c, 1,
                pv_vp_on ? PV_VP_XMIN : 0, pv_vp_on ? PV_VP_XMAX : PV_W,
                pv_vp_on ? PV_VP_CY0 : PV_Y0, pv_vp_on ? PV_VP_CY1 : (PV_Y0 + PV_H));
}

static PV_NOINLINE void pv_box(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    if (w < 1 || h < 1) return;
    pv_line(x, y, x + w - 1, y, c);
    pv_line(x, y + h - 1, x + w - 1, y + h - 1, c);
    pv_line(x, y, x, y + h - 1, c);
    pv_line(x + w - 1, y, x + w - 1, y + h - 1, c);
}

static PV_NOINLINE void pv_fillbox(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t fill, uint16_t stroke)
{
    pv_rect(x, y, w, h, fill);
    pv_box(x, y, w, h, stroke);
}

static PV_NOINLINE void pv_occlude_seg(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t baseY)
{
    int32_t x;
    if (x1 < x0) return;
    for (x = x0; x <= x1; x++) {
        int32_t y = (x1 == x0) ? y1 : y0 + ((y1 - y0) * (x - x0)) / (x1 - x0);
        if (baseY > y) pv_rect(x, y, 1, baseY - y, PV_BG);
    }
}

static PV_NOINLINE void pv_poly_off_f(const int16_t *xs, const int16_t *ys, int nc, int32_t dx, int32_t dy, uint16_t c)
{
    int close = nc < 0, n = close ? -nc : nc, i;
    for (i = 0; i < n - 1; i++) pv_line(xs[i] + dx, ys[i] + dy, xs[i + 1] + dx, ys[i + 1] + dy, c);
    if (close && n > 2) pv_line(xs[n - 1] + dx, ys[n - 1] + dy, xs[0] + dx, ys[0] + dy, c);
}
static PV_NOINLINE void pv_poly_f(const int16_t *xs, const int16_t *ys, int nc, uint16_t c)
{
    pv_poly_off_f(xs, ys, nc, 0, 0, c);
}
#define pv_poly(xs, ys, n, c, close) pv_poly_f((xs), (ys), ((close) ? -(n) : (n)), (c))
#define pv_poly_off(xs, ys, n, dx, dy, c, close) \
    pv_poly_off_f((xs), (ys), ((close) ? -(n) : (n)), (dx), (dy), (c))

/* Shared Mechanical Edge Blur (approved Style A): paired opposite-phase high-frequency ghost outlines,
 * with optional speckled mechanical fuzz pixels along the polyline vertices. Zero heap / zero stack args! */
#define PV_BF(cl, lay, hot, pt) \
    ((uint32_t)(((cl) ? 1u : 0u) | (((uint32_t)(lay) & 7u) << 1) | ((hot) ? 16u : 0u) | ((pt) ? 32u : 0u)))
static PV_NOINLINE void pv_blur_poly_f(const int16_t *xs, const int16_t *ys, int n, uint32_t f, float t, float fuzz)
{
    int close = (int)(f & 1u), layers = (int)((f >> 1) & 7u);
    int hot = (int)((f >> 4) & 1u), particles = (int)((f >> 5) & 1u);
    int l, i;
    int32_t tick;
    if (fuzz <= 0.30f || n < 2) return;
    if (layers > 4) layers = 4;
    for (l = layers; l >= 1; l--) {
        float frac = (float)l / (float)layers;
        float ang = t * (52.0f + (float)l * 21.0f) + (float)l * 1.85f;
        int32_t ox = pv_irnd(pv_cos(ang) * fuzz * frac);
        int32_t oy = pv_irnd(pv_sin(ang * 1.37f + (float)l) * fuzz * frac);
        uint16_t colOut = (l == 1 ? PV_Y : (l == 2 ? PV_YD : PV_YF));
        uint16_t colSub = (l <= 2) ? PV_YD : PV_YF;
        if (ox || oy) {
            pv_poly_off(xs, ys, n, ox, oy, colOut, close);
            pv_poly_off(xs, ys, n, -ox, -oy, colSub, close);
        }
    }
    if (!particles) return;
    tick = (int32_t)pv_floor(t * 48.0f);
    for (i = 0; i < n; i++) {
        float jx = (pv_hash(i * 31 + tick * 7) - 0.5f) * 2.3f * fuzz;
        float jy = (pv_hash(i * 47 + tick * 11 + 3) - 0.5f) * 2.3f * fuzz;
        uint16_t sc = ((i % 5) == 0 && hot) ? PV_W_C : PV_YD;
        pv_pset(xs[i] + pv_irnd(jx), ys[i] + pv_irnd(jy), sc);
    }
}
#define pv_blur_poly_ex(xs, ys, n, cl, t, fuzz, lay, grn, hot, pt) \
    pv_blur_poly_f((xs), (ys), (n), PV_BF((cl), (lay), (hot), (pt)), (t), (fuzz))
#define pv_blur_poly(xs, ys, n, cl, t, fuzz, lay, grn, hot) \
    pv_blur_poly_f((xs), (ys), (n), PV_BF((cl), (lay), (hot), 1), (t), (fuzz))

/* Shared compact sine/chirp wave polyline helper for Plaity K4 waveform overlays (saves Flash vs repeated loops).
 * mode bit 0: apply sin(u*PI) window envelope; bit 1: quadratic u*u pitch-drop chirp phase. */
static PV_NOINLINE void pv_sin_wave(float x0, float x1, float cy, float amp, float cyc, float ph, uint16_t col, int mode)
{
    int16_t sx[29], sy[29];
    int i;
    for (i = 0; i <= 28; i++) {
        float u = (float)i * (1.0f / 28.0f);
        float env = (mode & 1) ? pv_sin(u * FM_PI) : 1.0f;
        float arg = ((mode & 2) ? (u * u) : u) * FM_TWO_PI * cyc + ph;
        sx[i] = (int16_t)pv_irnd(x0 + (x1 - x0) * u);
        sy[i] = (int16_t)pv_irnd(cy + pv_sin(arg) * amp * env);
    }
    pv_poly(sx, sy, 29, col, 0);
}

static PV_NOINLINE void pv_fill_poly_f(const int16_t *xs, const int16_t *ys, int n, uint32_t cols)
{
    uint16_t fill = (uint16_t)(cols & 0xFFFFu), stroke = (uint16_t)(cols >> 16);
    int32_t ymin = PV_H, ymax = -1, y;
    int i, j;
    for (i = 0; i < n; i++) {
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
    }
    if (ymin < 0) ymin = 0;
    if (ymax >= PV_H) ymax = PV_H - 1;
    for (y = ymin; y <= ymax; y++) {
        int16_t nx[16];
        int nn = 0;
        for (i = 0, j = n - 1; i < n; j = i++) {
            int32_t y0 = ys[i], y1 = ys[j];
            if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
                int32_t x = xs[i] + ((y - y0) * (xs[j] - xs[i])) / (y1 - y0);
                if (nn < 16) nx[nn++] = (int16_t)x;
            }
        }
        for (i = 1; i < nn; i++) {
            int16_t v = nx[i];
            j = i - 1;
            while (j >= 0 && nx[j] > v) { nx[j + 1] = nx[j]; j--; }
            nx[j + 1] = v;
        }
        for (i = 0; i + 1 < nn; i += 2)
            pv_rect(nx[i], y, nx[i + 1] - nx[i] + 1, 1, fill);
    }
    pv_poly(xs, ys, n, stroke, 1);
}
#define pv_fill_poly(xs, ys, n, fill, stroke) \
    pv_fill_poly_f((xs), (ys), (n), ((uint32_t)(fill) | ((uint32_t)(stroke) << 16)))

static PV_NOINLINE void pv_ell_arc(float cx, float cy, float rx, float ry, float a0, float a1, uint16_t c)
{
    int segs, i;
    int32_t px = 0, py = 0;
    if (rx < 0.6f || ry < 0.6f) return;
    segs = (int)((rx + ry) * 0.30f) + 10;
    if (segs > 32) segs = 32;
    for (i = 0; i <= segs; i++) {
        float a = pv_lerp(a0, a1, (float)i / (float)segs);
        int32_t x = pv_irnd(cx + pv_cos(a) * rx);
        int32_t y = pv_irnd(cy + pv_sin(a) * ry);
        if (i > 0) pv_line(px, py, x, y, c);
        px = x; py = y;
    }
}

static PV_NOINLINE void pv_arc(float cx, float cy, float r, float a0, float a1, uint16_t c)
{
    pv_ell_arc(cx, cy, r, r, a0, a1, c);
}

static PV_NOINLINE void pv_ello(float cx, float cy, float rx, float ry, uint16_t c)
{
    pv_ell_arc(cx, cy, rx, ry, 0.0f, FM_TWO_PI, c);
}

static PV_NOINLINE void pv_ell_fill(float cx, float cy, float rx, float ry, uint16_t c)
{
    int32_t iy, ryi = pv_irnd(ry), icx = pv_irnd(cx), icy = pv_irnd(cy);
    if (rx < 0.6f || ry < 0.6f) return;
    for (iy = -ryi; iy <= ryi; iy++) {
        float u = (float)iy / (ry > 0.5f ? ry : 0.5f);
        float q = 1.0f - u * u;
        if (q > 0.0f) {
            int32_t hw = pv_irnd(rx * pv_sqrt(q));
            pv_rect(icx - hw, icy + iy, hw * 2 + 1, 1, c);
        }
    }
}
#define pv_ell(cx, cy, rx, ry, c, f) \
    ((f) ? pv_ell_fill((cx), (cy), (rx), (ry), (c)) : pv_ello((cx), (cy), (rx), (ry), (c)))

static PV_NOINLINE void pv_felle_f(float cx, float cy, float rx, float ry, uint32_t cols)
{
    pv_ell_fill(cx, cy, rx, ry, (uint16_t)(cols & 0xFFFFu));
    pv_ello(cx, cy, rx, ry, (uint16_t)(cols >> 16));
}
#define pv_felle(cx, cy, rx, ry, fill, stroke) \
    pv_felle_f((cx), (cy), (rx), (ry), ((uint32_t)(fill) | ((uint32_t)(stroke) << 16)))

static PV_NOINLINE void pv_circ_fill(float cx, float cy, float r, uint16_t c) { pv_ell_fill(cx, cy, r, r, c); }
static PV_NOINLINE void pv_circ_out(float cx, float cy, float r, uint16_t c)  { pv_ello(cx, cy, r, r, c); }
#define pv_circ(cx, cy, r, c, f) \
    ((f) ? pv_circ_fill((cx), (cy), (r), (c)) : pv_circ_out((cx), (cy), (r), (c)))

static PV_NOINLINE void pv_orb(float x, float y, float r, uint16_t body, uint16_t dim, int hot)
{
    if (r >= 1.6f) pv_circ(x, y, r + 1.5f, dim, 0);
    pv_circ(x, y, r, body, 1);
    if (r >= 2.8f) pv_psetf(x - r * 0.35f, y - r * 0.35f, PV_W_C);
    if (hot && r >= 2.2f) pv_circ(x, y, r * 0.45f, PV_W_C, 1);
}

static PV_NOINLINE void pv_quad(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t c)
{
    int i;
    int32_t px = pv_irnd(x0), py = pv_irnd(y0);
    for (i = 1; i <= 12; i++) {
        float u = (float)i * (1.0f / 12.0f), iu = 1.0f - u;
        int32_t x = pv_irnd(iu * iu * x0 + 2.0f * iu * u * x1 + u * u * x2);
        int32_t y = pv_irnd(iu * iu * y0 + 2.0f * iu * u * y1 + u * u * y2);
        pv_line(px, py, x, y, c);
        px = x; py = y;
    }
}

typedef struct { float x, y, z, p; } pv_p3_t;

static PV_NOINLINE pv_p3_t pv_proj3(float x, float y, float z, float cx, float cy, float el)
{
    static float last_el = -99.0f, c_el = 1.0f, s_el = 0.0f;
    float y1, z1, p;
    if (el != last_el) { last_el = el; c_el = pv_cos(el); s_el = pv_sin(el); }
    y1 = y * c_el + z * s_el;
    z1 = -y * s_el + z * c_el;
    p = 270.0f / (270.0f - z1);
    {
        pv_p3_t r = { cx + x * p, cy + y1 * p, z1, p };
        return r;
    }
}

/* ===================================================== 0. PLAITY VIRT AN === */
static PV_NOINLINE void pv_draw_saw(float cx, float cy, float R, int teeth, float td, float skew, float ang, uint16_t col, int hot)
{
    int i;
    int32_t fx = 0, fy = 0, px = 0, py = 0;
    float invT = FM_TWO_PI / (float)teeth;
    pv_circ(cx, cy, R - td * 0.7f, PV_BG, 1);
    for (i = 0; i < teeth; i++) {
        float a0 = ang + (float)i * invT;
        float a1 = a0 + (0.35f + skew * 0.45f) * invT;
        float a2 = a0 + 0.72f * invT;
        int32_t x0 = pv_irnd(cx + pv_cos(a0) * (R - td)), y0 = pv_irnd(cy + pv_sin(a0) * (R - td));
        int32_t x1 = pv_irnd(cx + pv_cos(a1) * R),        y1 = pv_irnd(cy + pv_sin(a1) * R);
        int32_t x2 = pv_irnd(cx + pv_cos(a2) * (R - td * 0.92f)), y2 = pv_irnd(cy + pv_sin(a2) * (R - td * 0.92f));
        if (i == 0) { fx = x0; fy = y0; } else pv_line(px, py, x0, y0, col);
        pv_line(x0, y0, x1, y1, col);
        pv_line(x1, y1, x2, y2, col);
        px = x2; py = y2;
    }
    pv_line(px, py, fx, fy, col);
    pv_circ(cx, cy, R * 0.78f, PV_L, 0);
    pv_circ(cx, cy, R * 0.68f, PV_YD, 0);
    for (i = 0; i < 4; i++) {
        float a = ang + (float)i * (FM_PI * 0.5f), ca = pv_cos(a), sa = pv_sin(a);
        pv_linef(cx + ca * R * 0.28f, cy + sa * R * 0.28f, cx + ca * R * 0.62f, cy + sa * R * 0.62f, PV_D);
    }
    pv_circ(cx + 1.0f, cy + 1.0f, R * 0.22f, PV_L, 0);
    pv_circ(cx, cy, R * 0.22f, PV_YD, 1);
    pv_circ(cx, cy, R * 0.22f, hot ? PV_W_C : PV_Y, 0);
    pv_circ(cx, cy, R * 0.09f, PV_BG, 1);
}

static void pv_virt_an(const pv_ctx_t *p)
{
    static const int16_t PLANK_X[4] = {24, 216, 228, 12};
    static const int16_t PLANK_Y[4] = {110, 110, 121, 121};
    const float woodY = 114.0f;
    float r[2], cy[2];
    static const float BX[2] = {60.0f, 180.0f};
    int i, ns;
    /* HARM (k3) scales secondary blade radius; TIMBRE (k1) & MORPH (k2) drive blade teeth, spin & bridge wave */
    r[0] = 28.0f + p->k1 * 7.0f + p->hit * 1.5f;
    r[1] = 16.0f + p->k3 * 22.0f + p->hit * 1.5f;
    for (i = 0; i < 2; i++) {
        int32_t iy;
        int teeth = (i ? 6 : 8) + pv_irnd(i ? (p->k3 * 14.0f + p->k1 * 6.0f) : (p->k1 * 14.0f));
        float tdepth = 2.2f + p->k2 * 6.5f;
        float skew = i ? (1.0f - p->k2) : p->k2;
        float ang = i ? -(0.7f * p->t + 3.4f * p->tk[0]) : (0.7f * p->t + 3.0f * p->tk[0]);
        cy[i] = woodY - r[i] + 7.0f;
        iy = pv_irnd(cy[i]);
        pv_fillbox((int32_t)BX[i] - 4, iy, 8, 132 - iy, PV_L, PV_D);
        pv_arc(BX[i], cy[i], r[i] + 4.5f, i ? (FM_PI * 1.1f) : (FM_PI * 0.95f), i ? (FM_PI * 2.05f) : (FM_PI * 1.9f),
               (i && p->k4 > 0.45f) ? PV_Y : PV_YD);
        if (p->hit > 0.12f || p->k1 > 0.65f) {
            float blurA = (0.06f + p->k1 * 0.08f + p->hit * 0.13f) * (i ? -1.0f : 1.0f);
            pv_draw_saw(BX[i], cy[i], r[i], teeth, tdepth, skew, ang - blurA, p->hit > 0.35f ? PV_YD : PV_YF, 0);
        }
        pv_draw_saw(BX[i], cy[i], r[i], teeth, tdepth, skew, ang, i ? PV_W_C : PV_Y, p->hit > 0.30f);
    }
    /* 3D perspective horizontal wood plank + recessed saw kerf grooves + bevelled workbench apron */
    pv_fill_poly(PLANK_X, PLANK_Y, 4, PV_BG, PV_YD);
    pv_line(20, 114, 220, 114, PV_YF);
    pv_line(16, 118, 224, 118, PV_YF);
    pv_fillbox(12, 121, 217, 10, PV_BG, PV_YD);
    pv_line(12, 121, 228, 121, p->hit > 0.35f ? PV_W_C : PV_Y);
    for (i = 21; i < 224; i += 10) pv_line(i, 123, i, 129, PV_YF);
    pv_line(15, 125, 225, 125, PV_L);
    pv_rect(10, 132, 220, 6, PV_L);
    pv_line(10, 132, 230, 132, PV_GR);
    for (i = 20; i < 224; i += 14) pv_rect(i, 134, 4, 2, PV_D);
    /* Glowing saw kerf slots cutting into the 3D top deck */
    pv_line(59, 111, 58, 119, p->hit > 0.25f ? PV_W_C : PV_Y);
    pv_line(61, 111, 61, 119, PV_YD);
    pv_rect(58, 117, 4, 4, p->hit > 0.25f ? PV_W_C : PV_Y);
    pv_line(179, 111, 178, 119, (p->hit > 0.25f || p->k4 > 0.55f) ? PV_W_C : PV_Y);
    pv_line(181, 111, 181, 119, PV_YD);
    pv_rect(178, 117, 4, 4, (p->hit > 0.25f || p->k4 > 0.55f) ? PV_W_C : PV_Y);
    {
        float wx0 = BX[0] + r[0] * 0.42f, wx1 = BX[1] - r[1] * 0.42f;
        float pw = 0.08f + p->k1 * 0.84f; /* TIMBRE: bold pulse-width sweep */
        float amp = 7.0f + p->k2 * 9.0f + p->hit * 10.0f;
        float wPhBase = 0.6f * p->t + 1.1f * p->tk[0];
        int16_t xs[41], ys[41], ya[41];
        pv_dlinef(BX[0], cy[0], BX[1], cy[1], PV_L);
        for (i = 0; i <= 40; i++) {
            float u = (float)i * 0.025f;
            float ph = pv_frac(u * (1.5f + p->k3 * 3.0f) - wPhBase);
            float saw = 1.0f - 2.0f * ph;
            float sq  = ph < pw ? 0.95f : -0.95f;
            float tri = ph < 0.5f ? (4.0f * ph - 1.0f) : (3.0f - 4.0f * ph);
            float v = (p->k2 < 0.5f) ? pv_lerp(tri, saw, p->k2 * 2.0f)
                                     : pv_lerp(saw, sq, (p->k2 - 0.5f) * 2.0f);
            float env = pv_sin(u * FM_PI);
            float ymid = pv_lerp(cy[0], cy[1], u);
            /* K4 RAW: raw unfiltered saw/square harmonic edge overlaid on the bridge wave */
            float rawV = (ph < 0.5f ? 0.95f : -0.95f) * 0.55f + saw * 0.45f;
            xs[i] = (int16_t)pv_irnd(pv_lerp(wx0, wx1, u));
            ys[i] = (int16_t)pv_irnd(ymid + v * amp * env);
            ya[i] = (int16_t)pv_irnd(ymid + rawV * (amp * (0.25f + 0.95f * p->k4)) * env);
        }
        if (p->k4 > 0.08f) pv_poly(xs, ya, 41, p->k4 > 0.55f ? PV_W_C : PV_YD, 0);
        pv_poly(xs, ys, 41, p->hit > 0.30f ? PV_W_C : PV_Y, 0);
    }
    /* Kerf sparks launch cleanly from the saw cuts on each note played (RAW adds hotter spark shower) */
    if (p->age < 0.58f) {
        ns = 6 + pv_irnd(p->k1 * 8.0f + p->k2 * 5.0f + p->k4 * 10.0f);
        for (i = 0; i < ns; i++) {
            float ph = p->age * (1.7f + pv_hash(i * 19 + (int32_t)p->atk * 7) * 1.1f);
            if (ph < 1.0f) {
                float sx = BX[i & 1] + ((i & 1) ? 1.0f : -1.0f) * (ph * (20.0f + p->k1 * 20.0f) + 3.0f);
                float sy = woodY - ph * (14.0f + pv_hash(i * 13 + 3) * (12.0f + p->k2 * 10.0f)) + ph * ph * 14.0f;
                pv_psetf(sx, sy, ph < (0.35f + p->k4 * 0.25f) ? PV_W_C : PV_Y);
            }
        }
    }
}

/* ===================================================== 1. PLAITY WAVSHP === */
static void pv_wavshp(const pv_ctx_t *p)
{
    float vx = PV_CX + (p->k2 - 0.5f) * 34.0f, vy = PV_CY - 8.0f;
    int layers = 4 + pv_irnd(p->k1 * 4.0f), l, i;
    for (l = layers; l >= 0; l--) {
        float u = (float)l / (float)layers, sc = 1.0f - u * 0.74f;
        float cx = pv_lerp(PV_CX, vx, u), cy = pv_lerp(PV_CY, vy, u);
        float hw = 96.0f * sc, hh = 58.0f * sc;
        float pulse = (p->age < 0.85f) ? pv_exp(-fm_fabsf(u - p->age * 1.65f) * 7.5f) : 0.0f;
        int steps = l ? 32 : 96;
        int16_t xs[97], ys[97];
        pv_box(pv_irnd(cx - hw), pv_irnd(cy - hh), pv_irnd(hw * 2.0f), pv_irnd(hh * 2.0f),
               l == 0 ? PV_L : (u < 0.45f ? RGB(30, 27, 24) : RGB(18, 16, 14)));
        for (i = 0; i <= steps; i++) {
            float fu = (float)i / (float)steps;
            float ph = pv_frac(fu * 1.0f + p->t * 0.14f);
            float w = plaits_wavshp_sample(ph, p->k1, p->k2, p->k3, l == 0 ? p->k4 : 0.0f, p->note);
            xs[i] = (int16_t)pv_irnd(cx + (fu * 2.0f - 1.0f) * hw * 0.90f);
            ys[i] = (int16_t)pv_irnd(cy - w * hh * (0.72f + p->hit * 0.12f + pulse * 0.22f));
        }
        pv_poly(xs, ys, steps + 1,
                l == 0 ? ((p->hit > 0.35f || pulse > 0.55f) ? PV_W_C : PV_Y)
                       : (pulse > 0.55f ? PV_W_C : (pulse > 0.25f ? PV_Y
                       : (u < 0.5f ? PV_YD : PV_YF))), 0);
    }
    {
        float fu = (p->age < 0.70f) ? (p->age * (1.0f / 0.70f)) : pv_frac(p->t * 0.24f);
        float ph = pv_frac(fu + p->t * 0.14f);
        float w = plaits_wavshp_sample(ph, p->k1, p->k2, p->k3, p->k4, p->note);
        pv_orb(PV_CX + (fu * 2.0f - 1.0f) * 86.0f, PV_CY - w * 44.0f * (0.94f + p->hit * 0.16f),
               2.4f + p->hit * 1.6f, PV_W_C, PV_YD, 1);
    }
}

/* ========================================================= 2. PLAITY FM === */
static PV_NOINLINE void pv_dish(float x, float y, float dir, float tilt, float sc, uint16_t col, int hot, float *fx, float *fy)
{
    int16_t xs[15], ys[15], rx[21], ry[21];
    int i;
    float ct = pv_cos(tilt), st = pv_sin(tilt);
    float mcx = x + dir * (12.5f * sc * ct), mcy = y + (12.5f * sc * st);
    /* 3D 3-leg tripod stand on elliptical pedestal pad */
    pv_ell(x - dir * 1.0f, y + 41.0f, 13.0f, 3.2f, PV_BG, 1);
    pv_ell(x - dir * 1.0f, y + 41.0f, 13.0f, 3.2f, PV_GR, 0);
    pv_linef(x - dir * 2.0f, y + 4.0f, x - dir * 2.0f, y + 38.0f, PV_L); /* rear depth leg */
    pv_linef(x - dir * 2.0f, y + 4.0f, x - dir * 11.0f, y + 41.0f, PV_D);
    pv_linef(x - dir * 2.0f, y + 4.0f, x + dir * 8.0f,  y + 41.0f, PV_D);
    pv_linef(x - dir * 8.0f, y + 33.0f, x + dir * 5.0f, y + 33.0f, PV_L);
    /* Parabolic rear dish silhouette */
    for (i = -7; i <= 7; i++) {
        float u = (float)i * (1.0f / 7.0f), lx = u * u * 12.5f * sc, ly = u * 26.0f * sc;
        xs[i + 7] = (int16_t)pv_irnd(x + dir * (lx * ct - ly * st));
        ys[i + 7] = (int16_t)pv_irnd(y + (lx * st + ly * ct));
    }
    pv_poly(xs, ys, 15, col, 0);
    /* 3D elliptical dish mouth aperture + recessed inner reflector ring */
    for (i = 0; i <= 20; i++) {
        float a = (float)i * (FM_TWO_PI * 0.05f);
        float lx = pv_cos(a) * 5.2f * sc, ly = pv_sin(a) * 26.0f * sc;
        rx[i] = (int16_t)pv_irnd(mcx + dir * (lx * ct - ly * st));
        ry[i] = (int16_t)pv_irnd(mcy + (lx * st + ly * ct));
    }
    pv_poly(rx, ry, 21, PV_D, 0);
    /* Front half of elliptical dish rim lit brightly for 3D depth */
    pv_poly(rx, ry, 6, col, 0);
    pv_poly(rx + 15, ry + 15, 6, col, 0);
    /* Inner recessed parabolic ring */
    {
        float icx = x + dir * (5.2f * sc * ct), icy = y + (5.2f * sc * st);
        for (i = 0; i <= 16; i++) {
            float a = (float)i * (FM_TWO_PI * 0.0625f);
            float lx = pv_cos(a) * 2.6f * sc, ly = pv_sin(a) * 14.0f * sc;
            rx[i] = (int16_t)pv_irnd(icx + dir * (lx * ct - ly * st));
            ry[i] = (int16_t)pv_irnd(icy + (lx * st + ly * ct));
        }
        pv_poly(rx, ry, 17, PV_L, 0);
    }
    pv_poly(xs, ys, 5, hot ? PV_W_C : PV_Y, 0);
    *fx = x + dir * (17.7f * sc * ct);
    *fy = y + (17.7f * sc * st);
    pv_linef(x, y, *fx, *fy, PV_W_C);
    pv_linef((float)xs[2], (float)ys[2], *fx, *fy, PV_D);
    pv_linef((float)xs[12], (float)ys[12], *fx, *fy, PV_D);
    pv_orb(*fx, *fy, hot ? 2.8f : 2.2f, hot ? PV_W_C : PV_Y, PV_YD, hot);
}

static void pv_fm(const pv_ctx_t *p)
{
    /* HARM (k3) = modulator/carrier frequency ratio (0.5x..6x), bold dish tilt & harmonic rings;
     * TIMBRE (k1) = FM modulation index & beam amplitude; MORPH (k2) = bipolar feedback; K4 = SUB octave wave. */
    float tilt = (p->k3 - 0.5f) * 0.72f, fxL, fyL, fxR, fyR;
    float modSc = 0.78f + p->k3 * 0.42f;
    float ratio = 0.5f * fm_exp2f(p->k3 * 3.6f);
    float carr = 1.0f + p->k3 * 2.2f;
    float fmIdx = 0.25f + p->k1 * 3.8f + p->hit * 1.15f;
    float fb = (p->k2 - 0.5f) * 2.0f;
    float amp = 9.0f + p->k1 * 22.0f + p->hit * 9.0f;
    float mPhase = 0.90f * p->t + 1.80f * p->tk[2];
    float cPhase = 0.75f * p->t + 0.90f * p->tk[2];
    int nRings = 2 + pv_irnd(p->k3 * 3.0f);
    int16_t xs[73];
    float win[73], by[73];
    int s, i;
    pv_dish(24.0f, 76.0f, 1.0f, tilt, 1.0f, PV_Y, p->hit > 0.25f, &fxL, &fyL);
    pv_dish(216.0f, 76.0f, -1.0f, -tilt, modSc, p->k3 > 0.65f ? PV_Y : PV_W_C, p->hit > 0.25f, &fxR, &fyR);
    /* Harmonic ratio emission rings fired from the modulator feedhorn on each note played */
    for (i = 0; i < nRings; i++) {
        float rAge = p->age - (float)i * 0.085f;
        if (rAge >= 0.0f && rAge < 0.55f) {
            float ph = rAge * (1.0f / 0.55f);
            float rr = 6.0f + ph * (16.0f + p->k3 * 28.0f);
            uint16_t rc = ph < 0.25f ? PV_W_C : (ph < 0.62f ? (p->k3 > 0.55f ? PV_Y : PV_YD) : PV_YF);
            pv_arc(fxR, fyR, rr, FM_PI - 0.65f + tilt, FM_PI + 0.65f + tilt, rc);
        }
    }
    for (i = 0; i <= 72; i++) {
        float u = (float)i * (1.0f / 72.0f);
        float pBoost = (p->age < 0.52f) ? (1.0f + 0.55f * pv_exp(-fm_fabsf((1.0f - u) - p->age * 2.0f) * 8.0f)) : 1.0f;
        xs[i] = (int16_t)pv_irnd(pv_lerp(fxL, fxR, u));
        by[i] = pv_lerp(fyL, fyR, u);
        win[i] = amp * pv_sin(u * FM_PI) * pBoost;
    }
    /* K4 SUB: deep half-frequency fundamental sub-octave wave rolling beneath the FM beam */
    if (p->k4 > 0.06f) {
        float subAmp = (8.0f + p->hit * 6.0f) * p->k4;
        pv_sin_wave(fxL, fxR, (fyL + fyR) * 0.5f, subAmp, 1.0f, -cPhase * 0.5f, p->k4 > 0.55f ? PV_Y : PV_YD, 1);
    }
    /* 3-strand true 2-op FM beam (73 points for crisp high-HARM metallic sidebands) */
    for (s = 0; s < 3; s++) {
        float ph = (float)s * (FM_TWO_PI / 3.0f);
        uint16_t col = s == 0 ? (p->hit > 0.30f ? PV_W_C : PV_Y) : (s == 1 ? PV_W_C : PV_YD);
        int16_t ys[73];
        for (i = 0; i <= 72; i++) {
            float u = (float)i * (1.0f / 72.0f);
            float mp = u * FM_TWO_PI * ratio - mPhase + (float)s * 0.35f;
            float mSig = pv_sin(mp + (fb > 0.0f ? fb * 1.15f * pv_sin(mp) : 0.0f));
            float cp = u * FM_TWO_PI * carr - cPhase + ph + fmIdx * mSig;
            float wave = pv_sin(cp + (fb < 0.0f ? fb * 0.85f * pv_sin(cp) : 0.0f));
            ys[i] = (int16_t)pv_irnd(by[i] + wave * win[i]);
        }
        pv_poly(xs, ys, 73, col, 0);
    }
    /* Metallic sideband shimmer sparks on note strike or high HARM ratios */
    if (p->hit > 0.15f || p->k3 > 0.55f) {
        int nSp = 4 + pv_irnd(p->k3 * 12.0f + p->hit * 10.0f);
        int32_t tick = (int32_t)pv_floor(p->t * 28.0f);
        for (i = 0; i < nSp; i++) {
            float u = 0.10f + pv_hash(i * 19 + tick) * 0.80f;
            float env = pv_sin(u * FM_PI);
            float sy = pv_lerp(fyL, fyR, u) + (pv_hash(i * 31 + tick * 3) * 2.0f - 1.0f) * amp * env;
            pv_psetf(pv_lerp(fxL, fxR, u), sy, (i & 3) == 0 ? PV_W_C : PV_Y);
        }
    }
    pv_line(12, 118, 228, 118, PV_L);
}

/* ====================================================== 3. PLAITY GRAIN === */
/* Real 3D Optical Blown-Glass Hourglass: turned elliptical wood/brass caps, 4 perspective pillars,
 * curved glass specular highlights, 3D elliptical sand meniscuses, and note-triggered grain cascade. */
static void pv_grain(const pv_ctx_t *p)
{
    /* MORPH (k2): neck/hole width (3..15 px) + grain stream width; HARM (k3): bottom sand/liquid pool level */
    float neck = 3.0f + p->k2 * 12.0f;
    float poolU = 0.88f - p->k3 * 0.42f; /* u along lower bulb (0=neck at y=83, 1=base at y=135) */
    float poolY = pv_lerp(83.0f, 135.0f, poolU);
    float poolW = pv_lerp(neck, 37.0f, pv_pow(poolU, 0.72f)) - 2.5f;
    float topU = 0.34f + p->k3 * 0.28f;
    float topY = pv_lerp(31.0f, 83.0f, topU);
    float topW = pv_lerp(37.0f, neck, pv_pow(topU, 1.38f)) - 2.0f;
    int i, d, n;
    int16_t sx[4], sy[4], px[4], py[4];

    /* 1. Rear perspective brass pillars (dimmer, slightly inset for 3D depth) */
    for (i = 0; i < 2; i++) {
        int32_t bx = i ? 162 : 78;
        pv_line(bx, 25, bx, 135, PV_D);
        pv_circ((float)bx, 83.0f, 2.0f, PV_L, 1);
    }

    /* 2. Bottom 3D elliptical turned-wood/brass plinth */
    pv_felle(PV_CX, 141.0f, 56.0f, 9.0f, PV_BG, PV_YD);
    pv_rect(64, 135, 113, 6, PV_BG);
    pv_line(64, 135, 64, 141, PV_YD);
    pv_line(176, 135, 176, 141, PV_YD);
    pv_felle(PV_CX, 135.0f, 56.0f, 9.0f, PV_BG, p->hit > 0.35f ? PV_W_C : PV_Y);
    pv_ell(PV_CX, 135.0f, 38.0f, 6.0f, PV_D, 0); /* recessed glass seating ring */

    /* 3. Upper sand funnel & lower sand/grain pool with 3D elliptical meniscuses */
    sx[0] = (int16_t)pv_irnd(PV_CX - topW); sx[1] = (int16_t)pv_irnd(PV_CX + topW);
    sx[2] = (int16_t)pv_irnd(PV_CX + neck * 0.85f); sx[3] = (int16_t)pv_irnd(PV_CX - neck * 0.85f);
    sy[0] = sy[1] = (int16_t)pv_irnd(topY); sy[2] = sy[3] = 82;
    pv_fill_poly(sx, sy, 4, PV_YF, PV_YD);
    pv_felle(PV_CX, topY, topW, fm_maxf(2.2f, topW * 0.19f), PV_YF, PV_YD);
    if (topW > 8.0f) pv_ell(PV_CX, topY, topW * 0.35f, fm_maxf(1.2f, topW * 0.08f), PV_Y, 0);

    px[0] = (int16_t)pv_irnd(PV_CX - poolW); px[1] = (int16_t)pv_irnd(PV_CX + poolW);
    px[2] = (int16_t)pv_irnd(PV_CX + 35.0f); px[3] = (int16_t)pv_irnd(PV_CX - 35.0f);
    py[0] = py[1] = (int16_t)pv_irnd(poolY); py[2] = py[3] = 134;
    pv_fill_poly(px, py, 4, PV_YF, PV_YD);
    pv_felle(PV_CX, 134.0f, 35.0f, 5.5f, PV_YF, PV_YD);
    pv_felle(PV_CX, poolY, poolW, fm_maxf(2.5f, poolW * 0.20f), PV_YF, p->hit > 0.30f ? PV_W_C : PV_Y);

    /* 4. 3D blown-glass walls + curved left specular highlight + right rim sheen + waist ring */
    for (d = 0; d < 2; d++) {
        int16_t xl[17], xr[17], yy[17];
        for (i = 0; i <= 16; i++) {
            float u = (float)i * 0.0625f;
            float w = d ? pv_lerp(neck, 37.0f, pv_pow(u, 0.72f)) : pv_lerp(37.0f, neck, pv_pow(u, 1.38f));
            xl[i] = (int16_t)pv_irnd(PV_CX - w);
            xr[i] = (int16_t)pv_irnd(PV_CX + w);
            yy[i] = (int16_t)pv_irnd(d ? pv_lerp(83.0f, 135.0f, u) : pv_lerp(31.0f, 83.0f, u));
        }
        pv_poly(xl, yy, 17, PV_GR, 0);
        pv_poly(xr, yy, 17, PV_GR, 0);
        /* Curved specular glass highlight stripe inside left glass wall */
        pv_poly_off(xl + 2, yy + 2, 13, 4, 0, d ? PV_D : PV_W_C, 0);
    }
    pv_ell(PV_CX, 83.0f, neck, fm_maxf(1.5f, neck * 0.26f), PV_D, 0);

    /* 5. Note-triggered grain cascade (K4 VOSIM: 1..2 lone grains -> 24-grain cascade) & surface ripples
     *    (K1 FORMNT: 0 ripples at low -> 8 concentric elliptical rings at high); zero idle trickle at rest. */
    if (p->age < 0.80f) {
        int nb = 1 + (p->k4 > 0.05f ? 1 : 0) + pv_irnd(p->k4 * 22.0f);
        for (i = 0; i < nb; i++) {
            float gAge = p->age - (float)i * 0.017f;
            if (gAge >= 0.0f && gAge < 0.36f) {
                float ph = gAge * (1.0f / 0.36f);
                float sp = (pv_hash(i * 37 + (int32_t)p->atk * 13) - 0.5f) * (neck * 1.55f);
                float maxS = poolW - 2.0f;
                if (sp > maxS) sp = maxS;
                if (sp < -maxS) sp = -maxS;
                int32_t gx = pv_irnd(PV_CX + sp);
                int32_t gy = pv_irnd(pv_lerp(82.0f, poolY, ph * ph));
                uint16_t gc = ph < (0.30f + p->k4 * 0.35f) ? PV_W_C : PV_Y;
                pv_pset(gx, gy, gc);
                if (ph > 0.35f) pv_pset(gx, gy - 1, PV_YD);
                if ((i & 3) == 0 && p->k4 > 0.50f) pv_pset(gx + 1, gy, gc);
            }
        }
    }
    n = (p->k1 < 0.08f) ? 0 : (1 + pv_irnd(p->k1 * 7.0f));
    for (i = 0; i < n; i++) {
        float rAge = p->age - 0.14f - (float)i * 0.062f;
        if (rAge >= 0.0f && rAge < 0.62f) {
            float rp = rAge * (1.0f / 0.62f);
            float maxRx = poolW - 1.5f;
            float rx = 3.0f + rp * (maxRx - 3.0f);
            float ry = 1.2f + rp * fm_minf(6.0f, poolW * 0.20f);
            if (rx > maxRx) rx = maxRx;
            if (rx > 2.5f)
                pv_ell(PV_CX, poolY, rx, ry, rp < (0.28f + p->k4 * 0.28f) ? PV_W_C : (rp < 0.68f ? PV_Y : PV_YD), 0);
        }
    }

    /* 6. Top 3D elliptical turned-wood/brass crown cap (clears PLAITY GRAIN title) + front brass pillars */
    pv_felle(PV_CX, 28.0f, 56.0f, 7.5f, PV_BG, PV_YD);
    pv_rect(64, 22, 113, 6, PV_BG);
    pv_line(64, 22, 64, 28, PV_YD);
    pv_line(176, 22, 176, 28, PV_YD);
    pv_felle(PV_CX, 22.0f, 56.0f, 7.5f, PV_BG, PV_Y);
    pv_ell(PV_CX, 22.0f, 44.0f, 5.5f, PV_YD, 0);
    for (i = 0; i < 2; i++) {
        int32_t bx = i ? 169 : 71;
        pv_line(bx, 30, bx, 138, PV_GR);
        pv_line(bx + (i ? -1 : 1), 30, bx + (i ? -1 : 1), 138, PV_D);
        pv_circ((float)bx, 83.0f, 2.8f, PV_YD, 1);
        pv_pset(bx - 1, 82, PV_Y);
        pv_circ((float)bx, 36.0f, 1.8f, PV_Y, 1);
        pv_circ((float)bx, 132.0f, 1.8f, PV_Y, 1);
    }
}

/* ===================================================== 4. PLAITY WAVTBL === */
static PV_NOINLINE float pv_wt_at(const pv_ctx_t *p, float u, int r, int act, float boost)
{
    /* Read directly from Plaits' real wav_integrated_waves 4x8x8 Flash wavetable bank;
     * K4 LO-FI bit-crushes ridge elevation into stepped lo-fi terraces. */
    float s = plaits_wavtbl_sample(u, p->k3, (float)r * (1.0f / 7.0f), p->k2);
    float gain = (act ? (20.0f + p->hit * 10.0f) : 13.0f) + boost;
    if (p->k4 > 0.08f) {
        float stp = 14.0f - p->k4 * 11.0f; /* 14 -> 3 vertical steps */
        s = pv_floor(s * stp + 0.5f) / stp;
    }
    return s * gain * (0.25f + 0.75f * pv_sin(u * FM_PI));
}

static void pv_wavtbl(const pv_ctx_t *p)
{
    const float wy = PV_CY - 12.0f;
    int actR = pv_irnd(p->k1 * 7.0f), r, i;
    pv_p3_t dot = {PV_CX, PV_CY, 0.0f, 1.0f};
    for (r = 0; r < 8; r++) {
        float z = ((float)r - 3.5f) * 16.0f;
        int isAct = (r == actR);
        float dRow = fm_fabsf((float)(r - actR));
        float rAge = p->age - dRow * 0.065f;
        float wPulse = (rAge >= 0.0f && rAge < 0.40f) ? pv_sin(rAge * (FM_PI / 0.40f)) : 0.0f;
        float boost = wPulse * (isAct ? 8.0f : 10.0f);
        int32_t baseY = pv_irnd(pv_proj3(-84.0f, 22.0f, z, PV_CX, wy, 0.44f).y + 18.0f);
        int16_t xs[37], ys[37];
        uint16_t col = isAct ? PV_W_C
                     : (wPulse > 0.55f ? PV_W_C : (wPulse > 0.18f ? PV_Y : (r > actR ? PV_Y : PV_YD)));
        for (i = 0; i <= 36; i++) {
            float u = (float)i * (1.0f / 36.0f);
            float uq = (p->k4 > 0.25f) ? (pv_floor(u * (28.0f - p->k4 * 18.0f)) / (28.0f - p->k4 * 18.0f)) : u;
            pv_p3_t pr = pv_proj3(pv_lerp(-84.0f, 84.0f, u), 22.0f - pv_wt_at(p, uq, r, isAct, boost), z, PV_CX, wy, 0.44f);
            xs[i] = (int16_t)pv_irnd(pr.x);
            ys[i] = (int16_t)pv_irnd(pr.y);
            if (i > 0) pv_occlude_seg(xs[i - 1], ys[i - 1], xs[i], ys[i], baseY);
        }
        pv_line(xs[0], baseY, xs[36], baseY, PV_L);
        pv_poly(xs, ys, 37, col, 0);
        if (isAct) {
            for (i = 0; i <= 36; i++) ys[i]--;
            pv_poly(xs, ys, 37, col, 0);
            dot = pv_proj3(pv_lerp(-84.0f, 84.0f, p->k2), 22.0f - pv_wt_at(p, p->k2, r, 1, boost), z, PV_CX, wy, 0.44f);
        }
    }
    if (p->k4 > 0.35f)
        pv_fillbox(pv_irnd(dot.x) - 3, pv_irnd(dot.y) - 3, 7, 7, PV_Y, PV_W_C);
    else
        pv_orb(dot.x, dot.y, 2.8f + p->hit * 1.6f, PV_Y, PV_YD, 1);
}

/* ===================================================== 5. PLAITY STRING === */
/* V4-C Hyperboloid Twisted Tension Curtain + Picked Style A: Ghost Envelope Strands + K4 PLUCK pick flash */
static void pv_string(const pv_ctx_t *p)
{
    float twist = (1.0f - p->k3) * 12.76f;
    int i;
    for (i = 0; i < 18; i++) {
        float u = (float)i * (1.0f / 17.0f), xTop = 24.0f + u * 192.0f;
        float xBot = pv_lerp(xTop, 216.0f - u * 192.0f, (1.0f - p->k3) * 0.48f);
        float baseMidX = (xTop + xBot) * 0.5f + pv_sin((u - 0.5f) * FM_PI) * twist;
        float focus = fm_fabsf(u - p->k1);
        float fBoost = fm_clampf(1.35f - focus * 2.2f, 0.35f, 1.35f);
        float amp = p->hit * (2.5f + p->k2 * 7.5f + p->k4 * 3.5f) * fBoost;
        float pluckDur = 0.065f + p->k4 * 0.055f;
        int pluck = (p->k4 > 0.12f && p->age < pluckDur && focus < 0.28f);
        float pluckEnv = pluck ? (1.0f - p->age / pluckDur) : 0.0f;
        uint16_t col = (focus < 0.18f || pluckEnv > 0.45f) ? PV_W_C : (focus < 0.4f ? PV_Y : PV_YD);
        uint16_t colDim = focus < 0.25f ? PV_YD : PV_YF;
        float coreOff = amp * 0.28f * pv_sin(p->t * (68.0f + (float)i * 5.1f));
        if (amp > 0.45f) {
            float env1 = amp * (0.85f + 0.15f * pv_sin(p->t * (54.0f + (float)i * 4.7f)));
            float env2 = amp * 0.50f * pv_cos(p->t * (43.0f + (float)i * 3.3f));
            pv_quad(xTop, 20.0f, baseMidX + env1, 83.0f, xBot, 146.0f, PV_YF);
            pv_quad(xTop, 20.0f, baseMidX - env1, 83.0f, xBot, 146.0f, PV_YF);
            pv_quad(xTop, 20.0f, baseMidX + env2, 83.0f, xBot, 146.0f, colDim);
            pv_quad(xTop, 20.0f, baseMidX - env2, 83.0f, xBot, 146.0f, colDim);
        }
        /* K4 PLUCK: brief angular pick bend at note attack that snaps rapidly back into the vibrating string */
        if (pluck) {
            float dec = pluckEnv * pluckEnv;
            float pickX = baseMidX + coreOff * (1.0f - dec)
                        + ((i & 1) ? 1.0f : -1.0f) * (2.5f + p->k4 * 8.5f) * fBoost * dec;
            uint16_t pCol = pluckEnv > 0.35f ? PV_W_C : col;
            pv_linef(xTop, 20.0f, pickX, 83.0f, pCol);
            pv_linef(pickX, 83.0f, xBot, 146.0f, pCol);
            if (pluckEnv > 0.45f) pv_psetf(pickX, 83.0f, PV_W_C);
        } else {
            pv_quad(xTop, 20.0f, baseMidX + coreOff, 83.0f, xBot, 146.0f, col);
        }
        if (focus < 0.14f && amp < 1.2f)
            pv_quad(xTop + 1.0f, 20.0f, baseMidX + 1.0f, 83.0f, xBot + 1.0f, 146.0f, col);
    }
}

/* ====================================================== 6. PLAITY SWARM === */
static PV_NOINLINE void pv_xf_poly(float x, float y, float c, float s, const float *lx, const float *ly, int n, uint16_t col)
{
    int16_t xs[7], ys[7];
    int k;
    for (k = 0; k < n; k++) {
        xs[k] = (int16_t)pv_irnd(x + lx[k] * c - ly[k] * s);
        ys[k] = (int16_t)pv_irnd(y + lx[k] * s + ly[k] * c);
    }
    pv_poly(xs, ys, n, col, 1);
}

static void pv_swarm(const pv_ctx_t *p)
{
    /* No outer circle; integrated tk phases + golden-angle per-creature slots; K4 GRAINS sheds granular dust trails */
    int n = 14 + pv_irnd(p->k1 * 12.0f + p->k3 * 8.0f), i;
    float waveR = (p->age < 0.85f) ? (p->age * 185.0f) : -99.0f;
    float chaos = p->k3 * p->k3;
    float orbBase = 0.55f * p->t + 0.45f * p->tk[0] + 0.85f * p->tk[2];
    float wingBase = 3.2f * p->t + 2.5f * p->tk[2];
    float spread = 14.0f + p->k1 * 145.0f; /* expands well past 240x154 viewport at high TIMBRE */
    for (i = 0; i < n; i++) {
        float h1 = pv_hash(i * 11 + 3), h2 = pv_hash(i * 17 + 7), h3 = pv_hash(i * 23 + 13);
        float dir = ((i % 5) == 0) ? -1.0f : 1.0f;
        float a = dir * (orbBase + h1 * (0.35f * p->t + 0.85f * p->tk[2])) + (float)i * 2.399963f
                + chaos * pv_sin(p->t * (2.2f + h2 * 3.0f) + (float)i) * 1.15f;
        float rx = 12.0f + h2 * spread + chaos * pv_sin(p->t * (1.8f + h3 * 2.5f) + (float)i * 2.1f) * (10.0f + p->k1 * 28.0f);
        float wHit = (waveR >= 0.0f) ? fm_clampf(1.0f - fm_fabsf(rx - waveR) * (1.0f / 26.0f), 0.0f, 1.0f) : 0.0f;
        float ry;
        float ca = pv_cos(a), sa = pv_sin(a);
        float cx = PV_CX + ca * rx, cy;
        float tx, ty, inv, sz, ph;
        uint16_t col;
        float lx[7], ly[7];
        rx += wHit * 9.0f;
        ry = rx * (0.56f + chaos * 0.24f * (h1 - 0.5f));
        cx = PV_CX + ca * rx;
        cy = PV_CY + sa * ry;
        tx = -sa * rx * dir + chaos * pv_cos(p->t * 3.0f + (float)i) * 18.0f;
        ty =  ca * ry * dir + chaos * pv_sin(p->t * 2.7f + (float)i) * 14.0f;
        inv = 1.0f / (pv_sqrt(tx * tx + ty * ty) + 0.01f);
        sz = 3.5f + h3 * (2.8f + p->k1 * 2.2f) + wHit * 1.4f;
        ph = wingBase + (float)i + wHit * 3.8f;
        col = (wHit > 0.20f) ? PV_W_C : ((i % 3 == 0) ? PV_W_C : ((i % 3 == 1) ? PV_Y : PV_YD));
        /* K4 GRAINS: fine sparkling granular trail motes shed behind each creature */
        if (p->k4 > 0.10f) {
            int ng = 1 + pv_irnd(p->k4 * 3.0f), g;
            for (g = 1; g <= ng; g++) {
                float d = (float)g * (4.0f + p->k4 * 4.5f);
                pv_psetf(cx - tx * inv * d + (pv_hash(i * 13 + g) - 0.5f) * 4.0f,
                         cy - ty * inv * d + (pv_hash(i * 19 + g) - 0.5f) * 4.0f,
                         g == 1 ? PV_Y : PV_YD);
            }
        }
        if (p->k2 < 0.5f) {
            float b = 1.0f - p->k2 * 2.0f, wy = sz * pv_lerp(0.5f, 1.2f - pv_sin(ph) * 0.55f * b, b);
            lx[0] = sz * 1.1f; ly[0] = 0.0f; lx[1] = -sz * 0.2f * b; ly[1] = -wy;
            lx[2] = -sz * 0.9f; ly[2] = 0.0f; lx[3] = lx[1]; ly[3] = wy;
            pv_xf_poly(cx, cy, tx * inv, ty * inv, lx, ly, 4, col);
        } else {
            float f = (p->k2 - 0.5f) * 2.0f, wag = pv_sin(ph) * 0.38f * f * sz;
            lx[0] = sz * 1.05f; ly[0] = 0.0f; lx[1] = sz * 0.1f; ly[1] = -sz * 0.44f;
            lx[2] = -sz * 0.65f; ly[2] = wag * 0.28f;
            lx[3] = -sz * (0.95f + 0.3f * f); ly[3] = -sz * 0.52f * f + wag;
            lx[4] = lx[3]; ly[4] = sz * 0.52f * f + wag;
            lx[5] = lx[2]; ly[5] = ly[2]; lx[6] = lx[1]; ly[6] = -ly[1];
            pv_xf_poly(cx, cy, tx * inv, ty * inv, lx, ly, 7, col);
        }
    }
}

/* ====================================================== 7. PLAITY MODAL === */
/* Unified seamless 3D solid morph (MATRL k3):
 *   0.00..0.36: Marimba Beam -> 0.36..0.68: Hollow Tube -> 0.68..1.00: Frame Drum -> Open Hollow Tilted Bowl
 * Sized to command the full showcase area between title bar and knobs, with exact silhouette-to-silhouette
 * front hoops, mouth-clipped interior acoustics, longitudinal surface meridians, and Style A Edge Blur. */
typedef struct {
    float u1, u2, u3, sqPow, aspectY, R, depth, bowlCurve, cxShift;
    float cr, sr, cy, sy, cp, sp, frontA, frontSpan;
    float blurDx, blurDy;
    const int16_t *clipX, *clipY;
} pv_modal_p_t;

static PV_NOINLINE pv_p3_t pv_modal_pt(const pv_modal_p_t *mp, float u, float theta, float rScale)
{
    float domeR, prof, ct = pv_cos(theta), st = pv_sin(theta), y0, z0, rad;
    float lx, ly, lz, x1, y1, x2, z2, y3, z3, persp;
    if (mp->bowlCurve > 0.001f) {
        float t = 1.0f - pv_pow(u + 1e-4f, 2.05f) * 0.92f;
        domeR = pv_pow(t > 1e-4f ? t : 1e-4f, 0.52f);
        prof = pv_lerp(1.0f, domeR, mp->bowlCurve);
    } else {
        prof = 1.0f;
    }
    if (mp->sqPow > 2.05f) {
        float e = 2.0f / mp->sqPow;
        float ast = fm_fabsf(st), act = fm_fabsf(ct);
        y0 = (st < 0.0f ? -1.0f : 1.0f) * pv_pow(ast + 1e-5f, e) * mp->aspectY;
        z0 = (ct < 0.0f ? -1.0f : 1.0f) * pv_pow(act + 1e-5f, e);
    } else {
        y0 = st * mp->aspectY;
        z0 = ct;
    }
    rad = mp->R * prof * rScale;
    lx = (mp->cxShift - u) * mp->depth;
    ly = y0 * rad;
    lz = z0 * rad;
    x1 = lx * mp->cr + ly * mp->sr;
    y1 = -lx * mp->sr + ly * mp->cr;
    x2 = x1 * mp->cy - lz * mp->sy;
    z2 = x1 * mp->sy + lz * mp->cy;
    y3 = y1 * mp->cp - z2 * mp->sp;
    z3 = y1 * mp->sp + z2 * mp->cp;
    persp = 320.0f / (320.0f - z3);
    {
        pv_p3_t out = { PV_CX + x2 * persp, (PV_CY + 8.0f) + y3 * persp, z3, persp };
        return out;
    }
}

static PV_NOINLINE int pv_in_poly36(int32_t x, int32_t y, const int16_t *px, const int16_t *py)
{
    int c = 0, i, j = 35;
    for (i = 0; i < 36; j = i++) {
        if (((py[i] > y) != (py[j] > y)) &&
            (x < (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i]))
            c = !c;
    }
    return c;
}

/* Shared 5-register-arg ring/arc drawer:
 *   mode 0 = full closed ring (28 segs), 1 = front-hemisphere exterior hoop (18 segs),
 *   2 = mouth-clipped recessed interior ring (28 segs, strictly inside projected mouth rimX/rimY). */
static PV_NOINLINE void pv_modal_ring(const pv_modal_p_t *mp, float u, float rScale, uint16_t col, int mode)
{
    int n = (mode == 1) ? 18 : 28;
    float a0 = (mode == 1) ? mp->frontA : 0.0f;
    float step = ((mode == 1) ? mp->frontSpan : FM_TWO_PI) / (float)n;
    int doBlur = (mode == 1 && (fm_fabsf(mp->blurDx) + fm_fabsf(mp->blurDy)) > 0.35f);
    pv_p3_t prev = pv_modal_pt(mp, u, a0, rScale);
    int prevIn = (mode == 2) ? pv_in_poly36(pv_irnd(prev.x), pv_irnd(prev.y), mp->clipX, mp->clipY) : 1;
    int i;
    for (i = 1; i <= n; i++) {
        pv_p3_t cur = pv_modal_pt(mp, u, a0 + (float)i * step, rScale);
        int curIn = (mode == 2) ? pv_in_poly36(pv_irnd(cur.x), pv_irnd(cur.y), mp->clipX, mp->clipY) : 1;
        if (prevIn && curIn) {
            if (doBlur) {
                pv_linef(prev.x + mp->blurDx, prev.y + mp->blurDy, cur.x + mp->blurDx, cur.y + mp->blurDy, PV_YF);
                pv_linef(prev.x - mp->blurDx, prev.y - mp->blurDy, cur.x - mp->blurDx, cur.y - mp->blurDy, PV_YF);
            }
            pv_linef(prev.x, prev.y, cur.x, cur.y, col);
        }
        prev = cur;
        prevIn = curIn;
    }
}

static void pv_modal(const pv_ctx_t *p)
{
    enum { N_RIM = 36, M_SIL = 12, N_ARC = 20 };
    /* BRIGHT luster tiers: [0]=matte dark (0..25%), [1]=satin bronze (25..72%), [2]=gleaming metal (72..100%)
     * cols: spec_mer/front_rib, flank_mer/mid_rib, sil/lip, rim */
    static const uint16_t MPAL[3][4] = {
        { RGB(68, 60, 44), RGB(34, 30, 24), RGB(68, 60, 44), PV_YD  },
        { PV_Y,            RGB(68, 60, 44), PV_YD,           PV_Y   },
        { PV_W_C,          PV_YD,           PV_Y,            PV_W_C },
    };
    pv_modal_p_t mp;
    float br = p->k1;
    int bt = br > 0.72f ? 2 : (br > 0.25f ? 1 : 0);
    const uint16_t *mpal = MPAL[bt];
    float sz = 0.62f + p->k2 * 0.50f; /* DECAY -> physical size: compact block (0%) .. full-canvas resonator (100%) */
    float pivot, yaw, roll;
    /* Restrained blur intensity (DECAY already scales size; blur scales only gently with k2) */
    float energy = p->hit * (0.65f + p->k2 * 0.35f);
    float fuzz = energy * (1.7f + br * 0.7f);
    int n_mer = 1 + bt * 2;
    int n_hoops = 2 + (int)(br * 4.5f);
    int16_t rimX[N_RIM], rimY[N_RIM];
    int16_t s1X[M_SIL + 1], s1Y[M_SIL + 1], s2X[M_SIL + 1], s2Y[M_SIL + 1];
    int16_t arcX[N_ARC + 1], arcY[N_ARC + 1];
    int16_t bodyX[M_SIL * 2 + N_ARC + 3], bodyY[M_SIL * 2 + N_ARC + 3];
    float thPos = 0.0f, thNeg = FM_PI, startA, spanA;
    float mcx = PV_CX, mcy = PV_CY;
    int revArc = 0, i, j, r, bn = 0;

    mp.u1 = pv_smoothstep(0.0f, 0.36f, p->k3);
    mp.u2 = pv_smoothstep(0.36f, 0.68f, p->k3);
    mp.u3 = pv_smoothstep(0.68f, 1.00f, p->k3);
    mp.sqPow = pv_lerp(6.0f, 2.0f, mp.u1);
    mp.aspectY = pv_lerp(0.68f, 1.0f, mp.u1);
    mp.R = (pv_lerp(34.0f, 43.0f, mp.u1) + mp.u2 * 14.0f + mp.u3 * 1.0f) * sz;
    mp.depth = (pv_lerp(180.0f, 156.0f, mp.u1) * (1.0f - mp.u2) + pv_lerp(25.0f, 64.0f, mp.u3) * mp.u2) * sz;
    mp.bowlCurve = mp.u3;
    mp.cxShift = pv_lerp(0.50f, 0.45f, mp.u3);
    mp.blurDx = (fuzz > 0.30f) ? (fuzz * 0.65f * pv_sin(p->t * 53.0f)) : 0.0f;
    mp.blurDy = (fuzz > 0.30f) ? (fuzz * 0.65f * pv_cos(p->t * 47.0f)) : 0.0f;
    mp.clipX = rimX;
    mp.clipY = rimY;

    pivot = pv_smoothstep(0.70f, 1.00f, p->k3);
    yaw = pv_lerp(0.54f, 0.28f, pivot);
    roll = pv_lerp(0.0f, 1.02f, pivot);
    mp.cr = pv_cos(roll); mp.sr = pv_sin(roll);
    mp.cy = pv_cos(yaw);  mp.sy = pv_sin(yaw);
    mp.cp = pv_cos(0.24f); mp.sp = pv_sin(0.24f);

    /* Project rim & locate exact projected outer silhouette meridians + front hemisphere span */
    {
        pv_p3_t c0 = pv_modal_pt(&mp, 0.0f, 0.0f, 0.0f);
        pv_p3_t c1 = pv_modal_pt(&mp, 1.0f, 0.0f, 0.0f);
        float ax = c0.x - c1.x, ay = c0.y - c1.y;
        float inv = 1.0f / (pv_sqrt(ax * ax + ay * ay) + 1e-4f);
        float nx, ny, maxD = -1e9f, minD = 1e9f;
        int bPos = 0, bNeg = N_RIM / 2;
        mcx = c0.x; mcy = c0.y;
        ax *= inv; ay *= inv;
        nx = -ay; ny = ax;
        for (i = 0; i < N_RIM; i++) {
            float th = (float)i * (FM_TWO_PI / (float)N_RIM);
            pv_p3_t pt = pv_modal_pt(&mp, 0.0f, th, 1.0f);
            float d = (pt.x - c0.x) * nx + (pt.y - c0.y) * ny;
            rimX[i] = (int16_t)pv_irnd(pt.x);
            rimY[i] = (int16_t)pv_irnd(pt.y);
            if (d > maxD) { maxD = d; bPos = i; }
            if (d < minD) { minD = d; bNeg = i; }
        }
        thPos = (float)bPos * (FM_TWO_PI / (float)N_RIM);
        thNeg = (float)bNeg * (FM_TWO_PI / (float)N_RIM);
        {
            float d12 = thNeg - thPos;
            float midA, dA1, dA2;
            pv_p3_t pA1, pA2;
            if (d12 < 0.0f) d12 += FM_TWO_PI;
            midA = thPos + d12 * 0.5f;
            pA1 = pv_modal_pt(&mp, 1.0f, midA, 1.0f);
            pA2 = pv_modal_pt(&mp, 1.0f, midA + FM_PI, 1.0f);
            dA1 = (pA1.x - c0.x) * (-ax) + (pA1.y - c0.y) * (-ay);
            dA2 = (pA2.x - c0.x) * (-ax) + (pA2.y - c0.y) * (-ay);
            if (dA1 >= dA2) {
                startA = thPos; spanA = d12; revArc = 0;
            } else {
                startA = thNeg; spanA = FM_TWO_PI - d12; revArc = 1;
            }
            pA1 = pv_modal_pt(&mp, 0.5f, midA, 1.0f);
            pA2 = pv_modal_pt(&mp, 0.5f, midA + FM_PI, 1.0f);
            if (pA1.z >= pA2.z) {
                mp.frontA = thPos; mp.frontSpan = d12;
            } else {
                mp.frontA = thNeg; mp.frontSpan = FM_TWO_PI - d12;
            }
        }
    }

    for (j = 0; j <= M_SIL; j++) {
        float u = (float)j * (1.0f / (float)M_SIL);
        pv_p3_t p1 = pv_modal_pt(&mp, u, thPos, 1.0f);
        pv_p3_t p2 = pv_modal_pt(&mp, u, thNeg, 1.0f);
        s1X[j] = (int16_t)pv_irnd(p1.x); s1Y[j] = (int16_t)pv_irnd(p1.y);
        s2X[j] = (int16_t)pv_irnd(p2.x); s2Y[j] = (int16_t)pv_irnd(p2.y);
    }
    for (j = 0; j <= N_ARC; j++) {
        float th = startA + spanA * ((float)j * (1.0f / (float)N_ARC));
        pv_p3_t pa = pv_modal_pt(&mp, 1.0f, th, 1.0f);
        arcX[j] = (int16_t)pv_irnd(pa.x); arcY[j] = (int16_t)pv_irnd(pa.y);
    }

    /* 1. Subtle stationary Ghost Blur behind outer contours & across all front wireframe lines */
    {
        int hit_hi = (p->hit > 0.35f);
        int layers = 2;
        int hot = (hit_hi || bt == 2);
        int doBlur = (fuzz > 0.30f);
        if (doBlur) {
            pv_blur_poly_ex(s1X, s1Y, M_SIL + 1, 0, p->t, fuzz, layers, 0, hot, 0);
            pv_blur_poly_ex(s2X, s2Y, M_SIL + 1, 0, p->t + 0.4f, fuzz, layers, 0, hot, 0);
            pv_blur_poly_ex(arcX, arcY, N_ARC + 1, 0, p->t + 0.8f, fuzz * 0.75f, layers, 0, hot, 0);
            pv_blur_poly_ex(rimX, rimY, N_RIM, 1, p->t, fuzz, layers, 0, hot, 0);
        }

        /* 2. Opaque pure-black sculpted body mask (zero milky surface wash) */
        for (j = 0; j <= M_SIL; j++) { bodyX[bn] = s1X[j]; bodyY[bn] = s1Y[j]; bn++; }
        if (!revArc) {
            for (j = 0; j <= N_ARC; j++) { bodyX[bn] = arcX[j]; bodyY[bn] = arcY[j]; bn++; }
        } else {
            for (j = N_ARC; j >= 0; j--) { bodyX[bn] = arcX[j]; bodyY[bn] = arcY[j]; bn++; }
        }
        for (j = M_SIL; j >= 0; j--) { bodyX[bn] = s2X[j]; bodyY[bn] = s2Y[j]; bn++; }
        pv_fill_poly(bodyX, bodyY, bn, PV_BG, PV_BG);

        /* 3. Longitudinal 3D surface flutes & specular sheen streaks (with subtle ghost blur on strike) */
        for (r = 1; r <= n_mer; r++) {
            float th = mp.frontA + mp.frontSpan * ((float)r / (float)(n_mer + 1));
            uint16_t mCol = (r == bt + 1) ? ((bt == 1 && !hit_hi) ? PV_YD : mpal[0]) : mpal[1];
            pv_p3_t prev = pv_modal_pt(&mp, 0.0f, th, 1.0f);
            for (j = 1; j <= M_SIL; j++) {
                pv_p3_t cur = pv_modal_pt(&mp, (float)j * (1.0f / (float)M_SIL), th, 1.0f);
                if (doBlur) {
                    pv_linef(prev.x + mp.blurDx, prev.y + mp.blurDy, cur.x + mp.blurDx, cur.y + mp.blurDy, PV_YF);
                    pv_linef(prev.x - mp.blurDx, prev.y - mp.blurDy, cur.x - mp.blurDx, cur.y - mp.blurDy, PV_YF);
                }
                pv_linef(prev.x, prev.y, cur.x, cur.y, mCol);
                prev = cur;
            }
        }

        /* 4. Exact silhouette-to-silhouette front contour hoops (with subtle ghost blur on strike) */
        for (r = 1; r <= n_hoops; r++) {
            float u = (float)r / (float)(n_hoops + 1);
            uint16_t ribCol = (r == 1 && hot) ? mpal[0]
                            : (r <= 2 ? (p->hit > 0.20f ? PV_YD : mpal[1]) : (bt == 2 ? PV_D : PV_L));
            pv_modal_ring(&mp, u, 1.0f, ribCol, 1);
        }

        /* 5. Crisp solid edges, dark hollow mouth fill & thick bevelled physical wall lip */
        {
            uint16_t silCol = hit_hi ? PV_Y : mpal[2];
            uint16_t rCol = hit_hi ? PV_W_C : mpal[3];
            uint16_t lipCol = hit_hi ? mpal[0] : mpal[2];
            pv_poly(s1X, s1Y, M_SIL + 1, silCol, 0);
            pv_poly(s2X, s2Y, M_SIL + 1, silCol, 0);
            pv_poly(arcX, arcY, N_ARC + 1, bt == 2 ? PV_YD : PV_D, 0);
            pv_fill_poly(rimX, rimY, N_RIM, PV_BG, rCol);
            pv_modal_ring(&mp, 0.0f, 0.92f, lipCol, 0);
        }

        /* 6. Material-specific interior acoustic detail (mouth-clipped for true 3D occlusion!) */
        if (mp.u3 > 0.08f) {
            for (r = 1; r <= 3; r++)
                pv_modal_ring(&mp, (float)r * 0.11f * mp.u3, 0.91f - (float)r * 0.04f,
                              (r == 1 && hit_hi) ? PV_YD : (r == 1 ? PV_D : PV_L), 2);
        } else if (mp.u2 > 0.30f) {
            float pulse = p->hit * 0.045f;
            for (r = 0; r < 3; r++) {
                uint16_t c = r == 0 ? (hit_hi ? PV_Y : PV_YD)
                                    : (r == 1 ? (hit_hi ? PV_YD : PV_D) : PV_L);
                pv_modal_ring(&mp, 0.0f, 0.74f - (float)r * 0.25f + pulse * (1.0f - (float)r * 0.3f), c, 0);
            }
        } else if (mp.u1 > 0.35f) {
            for (r = 1; r <= 3; r++)
                pv_modal_ring(&mp, (float)r * 0.08f, 0.90f, r == 1 ? PV_D : PV_L, 2);
        } else {
            pv_modal_ring(&mp, 0.0f, 0.68f, PV_D, 0);
            pv_modal_ring(&mp, 0.0f, 0.38f, PV_L, 0);
        }

        /* 7. K4 MALLET: strike shockwave ripples radiating from the impact point on the resonator */
        if (p->k4 > 0.06f && p->age < 0.42f) {
            float ph = p->age * (1.0f / 0.42f);
            pv_circ(mcx + 2.0f, mcy - 2.0f, 3.0f + ph * (12.0f + p->k4 * 16.0f),
                    ph < 0.40f ? PV_W_C : PV_YD, 0);
            if (p->k4 > 0.45f && p->age > 0.06f) {
                float ph2 = (p->age - 0.06f) * (1.0f / 0.36f);
                pv_circ(mcx + 2.0f, mcy - 2.0f, 2.0f + ph2 * (8.0f + p->k4 * 11.0f),
                        ph2 < 0.35f ? PV_Y : PV_YD, 0);
            }
        }
    }
}

/* =================================================== 8. PLAITY ADDITIVE === */
/* Symmetrical Cathedral Spectrum: 19 acoustically scaled cylindrical metal organ pipes (H1 grand
 * center pipe + 9 symmetrical outer pairs covering H2..H24) whose heights and illumination mirror
 * Plaits' exact AdditiveEngine::UpdateAmplitudes() spectrum (24 harmonics + 8 K4 ORGAN drawbars). */
static PV_NOINLINE float pv_add_eval(float center, float slope, float bumps, int n, float *dst)
{
    float sum = 0.001f;
    int i;
    for (i = 0; i < n; i++) {
        float order = fm_fabsf((float)i - center) * slope;
        float g = 1.0f - order;
        g += fm_fabsf(g);
        g *= g;
        g *= 1.0f + pv_sin(FM_TWO_PI * pv_frac(0.25f + order * bumps));
        g *= g; g *= g;
        dst[i] = g;
        sum += g;
    }
    return 1.0f / sum;
}

static void pv_additive(const pv_ctx_t *p)
{
    static const uint8_t ORG_H[8] = {0, 1, 2, 3, 5, 7, 9, 11};
    static const struct { uint8_t dx, pw, f, h0, h1; } RINGS[10] = {
        { 0, 12, 16,  0,  0}, /* Grand center pipe: H1 */
        {14, 10, 15,  1,  1}, /* H2 */
        {26,  8, 14,  2,  2}, /* H3 */
        {37,  8, 13,  3,  4}, /* H4..H5 */
        {48,  8, 13,  5,  6}, /* H6..H7 */
        {58,  6, 12,  7,  9}, /* H8..H10 */
        {67,  6, 11, 10, 12}, /* H11..H13 */
        {76,  6, 11, 13, 15}, /* H14..H16 */
        {85,  6, 10, 16, 19}, /* H17..H20 */
        {93,  4, 10, 20, 23}, /* H21..H24 */
    };
    /* Color palette indices: 0=D, 1=YD, 2=YF, 3=GR, 4=Y, 5=L, 6=BG, 7=W_C */
    static const uint8_t FBOX[4][6] = {
        { 22, 108, 196, 36, 6, 0}, { 84, 108,  72, 36, 6, 3},
        {106, 112,  28,  7, 5, 1}, { 16, 103, 209,  5, 6, 3}
    };
    static const uint8_t SLINES[13][5] = {
        { 85, 109,  89, 115, 0}, {155, 109, 151, 115, 0},
        { 89, 115,  89, 136, 5}, {151, 115, 151, 136, 5},
        {102, 137,  99, 144, 0}, {138, 137, 141, 144, 0},
        { 94, 125, 145, 125, 0}, { 91, 131, 148, 131, 1},
        { 91, 132, 148, 132, 2}, { 98, 137, 142, 137, 3},
        { 16, 103, 224, 103, 4}, { 18, 105, 222, 105, 0},
        { 24,  88, 216,  88, 5}
    };
    static const uint8_t C_PAL[3][5] = {
        {0, 1, 4, 4, 7}, /* colWall: D, YD, Y, Y, W_C */
        {5, 0, 0, 1, 1}, /* colDim:  L, D,  D, YD, YD */
        {0, 4, 4, 7, 7}, /* colSpec: D, Y,  Y, W_C, W_C */
    };
    static const int16_t WC_X[4] = {24, 216, 224, 16};
    static const int16_t WC_Y[4] = {98, 98, 103, 103};
    const uint16_t palc[8] = {PV_D, PV_YD, PV_YF, PV_GR, PV_Y, PV_L, PV_BG, PV_W_C};
    float amp[24], tmp[8];
    uint32_t org_mask = 0u;
    float raw_slope = (1.0f - 0.6f * p->k3) * p->k2;
    float slope = 0.01f + 1.99f * raw_slope * raw_slope * raw_slope;
    float bumps = 16.0f * p->k3 * p->k3;
    float margin = (1.0f / slope - 1.0f) / (1.0f + bumps);
    float peak = 1e-4f, inv, ceil_sc;
    int i, x, r;
    int nStops = (int)(p->k4 * 3.9f);

    /* 3D architectural organ casework base & terraced console */
    pv_fill_poly(WC_X, WC_Y, 4, PV_BG, PV_YD);
    for (i = 0; i < 4; i++) {
        pv_fillbox(FBOX[i][0], FBOX[i][1], FBOX[i][2], FBOX[i][3], palc[FBOX[i][4]], palc[FBOX[i][5]]);
        if (i == 1) pv_ell(PV_CX, 115.0f, 11.0f, 5.5f, PV_YF, 1);
    }
    for (x = 30; x <= 72; x += 10) {
        for (i = 0; i <= 130; i += 130) {
            pv_box(x + i, 114, 7, 24, PV_L);
            pv_line(x + i + 1, 115, x + i + 5, 115, PV_D);
        }
    }
    for (i = 0; i < 13; i++)
        pv_line(SLINES[i][0], SLINES[i][1], SLINES[i][2], SLINES[i][3], palc[SLINES[i][4]]);
    pv_rect(94, 121, 52, 4, PV_W_C);
    pv_rect(91, 127, 58, 4, PV_Y);
    for (x = 95; x < 146; x += 4) { pv_pset(x + 2, 121, PV_BG); pv_pset(x, 127, PV_BG); }
    if (p->hit > 0.08f) {
        int32_t kx = 93 + ((((int32_t)(p->note + 0.5f)) % 24) * 52) / 24;
        pv_rect(kx, 127, 4, 4, PV_W_C);
        pv_rect(kx + 1, 121, 3, 4, p->k4 > 0.30f ? PV_W_C : PV_Y);
    }
    for (i = 0; i < 3; i++) {
        int pulled = (i < nStops);
        int32_t sy = 119 + i * 4;
        uint16_t sc = pulled ? PV_W_C : PV_Y;
        if (pulled) { pv_line(86, sy, 88, sy, PV_YD); pv_line(152, sy, 154, sy, PV_YD); }
        pv_pset(pulled ? 89 : 87, sy, sc);
        pv_pset(pulled ? 151 : 152, sy, sc);
    }
    for (x = 107; x <= 133; x += 5) pv_line(x, 138, x + (x - 120) / 8, 143, PV_L);

    /* Exact Plaits AdditiveEngine spectrum (24 harmonics + K4 8-harmonic organ drawbars) */
    inv = pv_add_eval(p->k1 * (23.0f + margin) - 0.5f * margin, slope, bumps, 24, amp);
    for (i = 0; i < 24; i++) amp[i] *= inv;
    if (p->k4 > 0.005f) {
        inv = p->k4 * pv_add_eval(p->k1 * (7.0f + margin) - 0.5f * margin, slope, bumps, 8, tmp);
        for (i = 0; i < 8; i++) {
            int h = (int)ORG_H[i];
            float oa = tmp[i] * inv;
            amp[h] += oa;
            if (oa > amp[h] * 0.25f) org_mask |= (1u << h);
        }
    }
    for (i = 0; i < 24; i++) if (amp[i] > peak) peak = amp[i];
    inv = 1.0f / peak;
    ceil_sc = fm_clampf(0.62f + peak * 1.1f, 0.62f, 1.0f);

    /* Draw mirrored pipe rings outer-to-inner so grand center pipes sit cleanly in front */
    for (r = 9; r >= 0; r--) {
        int32_t dx = (int32_t)RINGS[r].dx;
        int32_t pw = (int32_t)RINGS[r].pw;
        int32_t hw = pw >> 1;
        int32_t foot = (int32_t)RINGS[r].f;
        int32_t minH = foot + 8, mouthY = 101 - foot, hh, topY, toeHalf, mH, om = 0, lv;
        int32_t py = 0, pw2 = 0;
        float max_a = 0.0f, rel, v = 0.0f, en;
        uint16_t colWall, colDim, colSpec, lipCol, pCol = PV_YD;
        for (i = (int)RINGS[r].h0; i <= (int)RINGS[r].h1; i++) {
            if (amp[i] > max_a) max_a = amp[i];
            if ((org_mask >> i) & 1u) om = 1;
        }
        rel = max_a * inv;
        if (rel > 1e-6f) {
            fm_bits_t fb;
            float u;
            fb.f = rel;
            u = fm_clampf((6.0206f * (float)(fb.i - 0x3F800000) * (1.0f / 8388608.0f) + 38.0f) * (1.0f / 38.0f), 0.0f, 1.0f);
            v = u * (0.25f + 0.75f * u) * ceil_sc;
        }
        hh = minH + (int32_t)(v * (float)(82 - minH) + 0.5f);
        topY = 101 - hh;
        en = fm_clampf(0.08f + v * 0.86f + p->hit * v * 0.25f, 0.0f, 1.0f);
        lv = (int32_t)(en * 5.2f);
        if (lv > 4) lv = 4;
        colWall = palc[C_PAL[0][lv]];
        colDim  = palc[C_PAL[1][lv]];
        colSpec = palc[C_PAL[2][lv]];
        lipCol  = (om && lv >= 2) ? PV_G : (lv >= 3 ? PV_W_C : colWall);
        toeHalf = hw >> 2;
        if (!toeHalf) toeHalf = 1;
        mH = hw + 1;
        if (mH > 6) mH = 6;
        if (p->age < 0.48f && lv >= 3) {
            float ph = p->age * (1.0f / 0.48f);
            py = topY - 2 - (int32_t)(ph * (4.0f + en * 5.0f) + 0.5f);
            pw2 = hw + (int32_t)(ph * 2.5f + 0.5f);
            pCol = ph < 0.35f ? PV_W_C : (ph < 0.72f ? PV_Y : PV_YD);
        }

        for (x = (dx ? -1 : 1); x <= 1; x += 2) {
            int32_t cx = 120 + x * dx;
            int32_t xl = cx - hw, xr = cx + hw;
            int32_t sx = xl + (pw >= 8 ? 3 : (pw >= 6 ? 2 : 1));
            /* 1. Tapered conical foot */
            pv_line(xl, mouthY, cx - toeHalf, 101, colDim);
            pv_line(xr, mouthY, cx + toeHalf, 101, colDim);
            pv_line(cx - toeHalf, 101, cx + toeHalf, 101, lv ? PV_GR : PV_D);
            /* 2. Cylindrical body + rim + 3D specular highlight */
            pv_fillbox(xl, topY, pw + 1, mouthY - topY + 1, PV_BG, colWall);
            pv_line(xr, topY + 1, xr, mouthY, colDim);
            pv_pset(xl, topY, PV_BG); pv_pset(xr, topY, PV_BG);
            if ((pw >= 6 || lv >= 2) && mouthY - 5 > topY + 3) {
                pv_line(sx, topY + 3, sx, mouthY - 5, colSpec);
                if (pw >= 10 && lv >= 3) pv_line(sx + 1, topY + 4, sx + 1, mouthY - 6, PV_YD);
            }
            if (pw >= 6) pv_line(xl + 1, topY + (pw >= 8 ? 2 : 1), xr - 1, topY + (pw >= 8 ? 2 : 1), colDim);
            if (py >= 15) pv_line(cx - pw2, py, cx + pw2, py, pCol);
            /* 3. Bevelled labium mouth + mint highlight on ORGAN drawbars */
            pv_line(xl + 1, mouthY - 1, cx, mouthY - mH, colWall);
            pv_line(xr - 1, mouthY - 1, cx, mouthY - mH, colWall);
            if (lipCol != colWall) pv_line(xl + 1, mouthY, xr - 1, mouthY, lipCol);
            if (lv >= 3) {
                pv_pset(cx, mouthY - 1, om ? PV_G : PV_W_C);
                if (pw >= 8) { pv_pset(cx - 1, mouthY - 1, PV_Y); pv_pset(cx + 1, mouthY - 1, PV_Y); }
            }
        }
    }
}

/* ====================================================== 9. PLAITY CHORD === */
/* Exact Plaits ChordBank 11-chord / 20-inversion 3-octave 3D keyboard transposed to the played
 * MIDI note, with exact root/BASS highlight (K4) and the real ChordEngine waveform in the backdrop. */
static void pv_chord(const pv_ctx_t *p)
{
    /* Exact semitone intervals from plaits/dsp/chords/chord_bank.cc (11 chords matching K3 CHORD) */
    static const int8_t CHORDS[11][4] = {
        {0, 0, 12, 12}, /* 0  OCT  */
        {0, 7,  7, 12}, /* 1  5TH  */
        {0, 5,  7, 12}, /* 2  SUS4 */
        {0, 3,  7, 12}, /* 3  MIN  */
        {0, 3,  7, 10}, /* 4  m7   */
        {0, 3, 10, 14}, /* 5  m9   */
        {0, 3, 10, 17}, /* 6  m11  */
        {0, 2,  9, 16}, /* 7  6/9  */
        {0, 4, 11, 14}, /* 8  M9   */
        {0, 4,  7, 11}, /* 9  M7   */
        {0, 4,  7, 12}, /* 10 MAJ  */
    };
    static const uint16_t BLK_MASK = 0x054Au; /* bits 1,3,6,8,10 = black keys */
    int ci = (int)pv_floor(p->k3 * 10.99f);
    float invF = p->k1 * 20.0f;
    int invInt, rot, baseNote = (int)pv_irnd(p->note);
    int midi[4], sn[4], nn = 0, rootKey = -1, bassKey = -1, minM = 200, maxM = -200, baseC = 48;
    int i, j, s, wi, pass;
    float noteX[36], arcPop = (p->age < 0.46f) ? pv_sin(p->age * (FM_PI / 0.46f)) * 7.0f : 0.0f;
    uint64_t mask = 0ull;

    if (ci < 0) ci = 0;
    if (ci > 10) ci = 10;
    if (invF > 19.999f) invF = 19.999f;
    if (invF < 0.0f) invF = 0.0f;
    invInt = (int)pv_floor(invF);
    rot = invInt & 3;

    /* Exact Plaits ChordBank::ComputeChordInversion pitch mapping (4 voices, octShift - 2) */
    for (i = 0; i < 4; i++) {
        int octShift = (3 + invInt - i) / 4;
        int m = baseNote + (int)CHORDS[ci][i] + (octShift - 2) * 12;
        if (i == rot && (invF - (float)invInt) >= 0.5f) m += 12;
        midi[i] = m;
        if (m < minM) minM = m;
        if (m > maxM) maxM = m;
    }
    /* Keep the 3-octave window C-aligned (default C3..B5 = MIDI 48..83), shifting by octaves if needed */
    while (maxM >= baseC + 36) baseC += 12;
    while (minM < baseC) baseC -= 12;
    for (i = 0; i < 4; i++) {
        int k = midi[i] - baseC;
        if (k < 0) k = 0;
        if (k > 35) k = 35;
        if (i == 0) rootKey = k;
        if (!((mask >> k) & 1ull)) {
            mask |= (1ull << k);
            sn[nn++] = k;
        }
    }
    /* K4 BASS: light the sub-octave root bass key an octave below root */
    if (p->k4 > 0.12f && rootKey >= 0)
        bassKey = rootKey >= 12 ? (rootKey - 12) : rootKey;
    for (i = 1; i < nn; i++) {
        int v = sn[i]; j = i - 1;
        while (j >= 0 && sn[j] > v) { sn[j + 1] = sn[j]; j--; }
        sn[j + 1] = v;
    }
    wi = 0;
    for (s = 0; s < 36; s++) {
        if (!((BLK_MASK >> (s % 12)) & 1u)) { noteX[s] = (float)(5 + wi * 11) + 4.5f; wi++; }
        else noteX[s] = (float)(5 + wi * 11) - 0.5f;
    }

    /* 1. Real ChordEngine audio waveform backdrop (from sel_preview, auto-scaled cleanly to y=8..54) */
#ifndef FLARE_BUILD
    {
        float pk = 0.08f, sc;
        int16_t wx[SEL_PREVIEW_N], wy[SEL_PREVIEW_N];
        uint16_t wCol = (p->hit > 0.30f) ? PV_W_C : (p->hit > 0.08f ? PV_Y : PV_YD);
        if (viz_claim(VIZ_SEL_PREV)) { sel_preview_dirty = 1; sel_render_preview(); }
        for (i = 0; i < SEL_PREVIEW_N; i++) {
            float a = fm_fabsf(sel_preview[i]);
            if (a > pk) pk = a;
        }
        sc = (15.0f + p->hit * 3.5f) / pk;
        pv_dlinef(10.0f, 36.0f, 230.0f, 36.0f, PV_L);
        for (i = 0; i < SEL_PREVIEW_N; i++) {
            wx[i] = (int16_t)(10 + (i * 220) / (SEL_PREVIEW_N - 1));
            wy[i] = (int16_t)pv_irnd(36.0f - sel_preview[i] * sc);
        }
        pv_poly(wx, wy, SEL_PREVIEW_N, wCol, 0);
    }
#endif

    /* 2. Harmonic interval arcs connecting the actual sounding chord notes (+ BASS octave anchor arc) */
    for (i = 0; i < nn - 1; i++) {
        float x1 = noteX[sn[i]], x2 = noteX[sn[i + 1]], rx = fm_maxf(4.0f, fm_fabsf(x2 - x1) * 0.5f);
        uint16_t aCol = (p->age < 0.18f ? PV_W_C : (p->hit > 0.12f ? PV_Y : PV_YD));
        pv_ell((x1 + x2) * 0.5f, 92.0f, rx, fm_minf(24.0f, 6.0f + rx * 0.28f + p->hit * 4.5f + arcPop), aCol, 0);
    }
    if (bassKey >= 0 && rootKey >= 0 && bassKey != rootKey) {
        float x1 = noteX[bassKey], x2 = noteX[rootKey], rx = fm_maxf(4.0f, (x2 - x1) * 0.5f);
        pv_ell((x1 + x2) * 0.5f, 92.0f, rx, fm_minf(26.0f, 8.0f + rx * 0.24f + p->k4 * 5.0f),
               p->k4 > 0.55f ? PV_W_C : PV_Y, 0);
    }

    /* 3. 3-octave (36-key, C..B x 3) Full-Width Crisp Modern keybed (10px ivory whites, 7px ebony sharps) */
    pv_rect(4, 92, 233, 56, PV_BG);
    for (pass = 0; pass < 2; pass++) {
        wi = 0;
        for (s = 0; s < 36; s++) {
            int blk = (int)((BLK_MASK >> (s % 12)) & 1u);
            if (!blk && pass == 1) { wi++; continue; }
            if (blk && pass == 0) continue;
            {
                int on = (int)((mask >> s) & 1ull);
                int isBass = (s == bassKey);
                int lit = on || isBass;
                int32_t press = (lit && p->hit > 0.15f) ? 2 : 0;
                if (!blk) {
                    int32_t x = 5 + wi * 11;
                    if (!lit) {
                        pv_rect(x, 94, 10, 42, RGB(204, 196, 182));
                        pv_rect(x, 136, 10, 2, RGB(134, 126, 114));
                    } else {
                        pv_rect(x, 94 + press, 10, 42, isBass ? PV_W_C : PV_Y);
                        pv_rect(x, 136 + press, 10, 2, isBass ? RGB(160, 150, 134) : PV_YD);
                        pv_rect(x + 3, 131 + press, 4, 2, isBass ? PV_Y : PV_W_C);
                    }
                    wi++;
                } else {
                    int32_t bx = 5 + wi * 11 - 4;
                    pv_rect(bx - 1, 94, 9, 27, PV_BG);
                    if (!lit) {
                        pv_rect(bx, 94, 7, 26, RGB(12, 12, 14));
                        pv_rect(bx + 1, 117, 5, 2, RGB(44, 44, 50));
                    } else {
                        pv_rect(bx, 94 + press, 7, 26 - press, isBass ? PV_W_C : PV_Y);
                        pv_rect(bx + 2, 116, 3, 2, isBass ? PV_Y : PV_W_C);
                    }
                }
            }
        }
    }
}

/* ===================================================== 10. PLAITY NOISE === */
/* V4-C Hybrid: Crescent-Moon Pixel Surf Horizon — K4 BANDS splits moonlit surf into twin parallel filter bands */
static void pv_noise(const pv_ctx_t *p)
{
    int32_t cell = pv_irnd(13.0f - p->k1 * 10.0f), py, px, ci, ncols = 0;
    float wavePh = 0.22f * p->t + 3.4f * p->tk[1];
    float waveAmp = (0.06f + p->k3 * 0.94f) * (0.38f + 0.62f * p->k2);
    float waveFreq = 0.8f + p->k3 * 5.2f;
    float chop = 0.12f + p->k3 * 2.1f;
    float invK2 = 1.0f - p->k2;
    float sparseOff = invK2 * invK2 * 0.44f;
    float bandOff = p->k4 * 52.0f;
    int32_t tTick = (int32_t)pv_floor(1.2f * p->t + 9.0f * p->tk[1]);
    float sinX[80], cosX[80];
    if (cell < 3) cell = 3;
    for (px = 0; px < PV_W && ncols < 80; px += cell) {
        float ax = (float)px * (FM_TWO_PI * (0.8f + p->k3 * 1.4f) / 240.0f);
        sinX[ncols] = pv_sin(ax);
        cosX[ncols] = pv_cos(ax);
        ncols++;
    }
    {
        const uint8_t *logo_bits = crescent_logo_unpack();
        for (py = 2; py < 46; py += cell) {
            for (px = 103; px < 137; px += cell) {
                int32_t lx = ((px + cell / 2 - 103) * CRESCENT_LOGO_W) / 34;
                int32_t ly = ((py + cell / 2 - 2) * CRESCENT_LOGO_H) / 44;
                int32_t lit = 0, dx, dy;
                for (dy = 0; dy < 3 && !lit && ly + dy < CRESCENT_LOGO_H; dy++)
                    for (dx = 0; dx < 3 && !lit && lx + dx < CRESCENT_LOGO_W; dx++) {
                        int32_t idx = (ly + dy) * CRESCENT_LOGO_W + (lx + dx);
                        if (logo_bits[idx >> 3] & (0x80 >> (idx & 7))) lit = 1;
                    }
                if (lit) pv_rect(px, py, cell, cell, PV_W_C);
            }
        }
    }
    for (py = 48; py < PV_H; py += cell) {
        float d = (float)(py - 48) * (1.0f / 106.0f), z = 1.0f / (0.12f + d * 1.3f);
        float invPW = 1.0f / (4.0f + p->k2 * 28.0f + d * (12.0f + p->k2 * 66.0f));
        float swBase = z * waveFreq - wavePh;
        float cz = pv_cos(z * 0.35f + wavePh * 0.25f), sz = pv_sin(z * 0.35f + wavePh * 0.25f);
        float glGain = 0.28f + p->k2 * 0.86f + p->hit * (0.18f + 0.22f * p->k2);
        /* Note-triggered moonlit surf crest rolling from the horizon toward the foreground */
        float crest = (p->age < 0.85f) ? (pv_exp(-fm_fabsf(d - p->age * 1.35f) * 11.0f) * 0.62f) : 0.0f;
        float jitter = (0.04f + p->k3 * 0.28f);
        for (ci = 0, px = 0; ci < ncols; ci++, px += cell) {
            float s1 = invPW * (1.0f + p->k4 * 0.6f);
            float gd1 = ((float)px - (PV_CX - bandOff)) * s1;
            float gd2 = ((float)px - (PV_CX + bandOff)) * s1;
            float gTerm = (1.0f / (1.0f + gd1 * gd1)) + (1.0f / (1.0f + gd2 * gd2)) * p->k4;
            {
                float sw = pv_sin(swBase + (sinX[ci] * cz + cosX[ci] * sz) * chop);
                float v = sw * 0.72f * waveAmp + gTerm * glGain + crest
                        + (pv_hash(px * 3 + py * 17 + tTick) - 0.5f) * jitter - sparseOff;
                if (v > 0.98f) pv_rect(px, py, cell, cell, PV_W_C);
                else if (v > 0.60f) pv_rect(px, py, cell, cell, PV_Y);
                else if (v > 0.24f) pv_rect(px, py, cell, cell, PV_YD);
                else if (v > -0.08f) pv_rect(px, py, cell, cell, PV_YF);
            }
        }
    }
}

/* ================================================== 11. PLAITY PARTICLE === */
static void pv_particle(const pv_ctx_t *p)
{
    /* k1 (DENS)=rain density/speed/streaks, k2 (FILTER)=light beams & angle,
     * k3 (SPREAD)=ripples, k4 (DRY)=raw unprocessed dry dust impulses (vertical spikes & crisp spark dots) */
    int nBeams = (p->k2 < 0.08f) ? 0 : (1 + pv_irnd(p->k2 * 6.0f));
    float tilt = pv_lerp(-40.0f, 84.0f, p->k2);
    float rainBase = 0.14f * p->t + 0.28f * p->tk[0];
    int n = 2 + pv_irnd(p->k1 * 32.0f);
    int r, i, k;
    for (r = 0; r < nBeams; r++) {
        float u = (nBeams == 1) ? 0.5f : ((float)r / (float)(nBeams - 1));
        int32_t x0 = pv_irnd(24.0f + u * 192.0f - tilt * 0.35f);
        int32_t x1 = x0 + pv_irnd(tilt);
        int32_t hw = 2 + pv_irnd(p->k2 * 3.0f);
        uint16_t bCol = (p->age < 0.22f && r == (int)(p->atk % (uint32_t)nBeams)) ? PV_YF : PV_RAY;
        for (k = -hw; k <= hw; k++) pv_line(x0 + k, 0, x1 + k, 126, bCol);
    }
    pv_line(0, 110, 239, 110, PV_D);
    for (i = 0; i < n; i++) {
        float ph = pv_frac(rainBase + p->t * pv_hash(i * 17 + 1) * 0.14f + pv_hash(i * 53 + 7));
        float hx = 16.0f + pv_hash(i * 29 + 3) * 208.0f;
        float tx = hx - tilt * 0.85f;
        float hy = 114.0f + pv_hash(i * 11 + 5) * 30.0f;
        if (ph < 0.58f) {
            float u = ph * (1.0f / 0.58f);
            float mx = pv_lerp(tx, hx, u) + pv_cos(p->t * 1.4f + (float)i) * (2.5f * (1.0f - p->k1 * 0.6f));
            float my = pv_lerp(4.0f, hy, u);
            float streak = 1.5f + p->k1 * 6.5f;
            float sx = mx - tilt * (streak / 115.0f), sy = my - streak;
            pv_linef(sx, sy, mx, my, p->k1 > 0.5f ? PV_W_C : PV_YD);
            pv_psetf(mx, my, PV_W_C);
        } else {
            float rp = (ph - 0.58f) * (1.0f / 0.42f);
            if (p->k4 > 0.10f && rp < 0.45f) {
                float spH = (3.0f + p->k4 * 12.0f) * (1.0f - rp * 2.1f);
                pv_linef(hx, hy, hx, hy - spH, rp < 0.20f ? PV_W_C : PV_Y);
            }
            if (p->k3 >= 0.05f) {
                float maxR = (10.0f + p->k3 * 36.0f + p->hit * 6.0f) * (1.0f - p->k4 * 0.35f);
                float rx = 4.0f + rp * maxR;
                pv_ell(hx, hy, rx, rx * 0.25f, rp < 0.35f ? PV_W_C : (rp < 0.72f ? PV_Y : PV_YD), 0);
                if (p->k3 > 0.35f && rp < 0.82f)
                    pv_ell(hx, hy, rx * 0.62f, rx * 0.16f, rp < 0.45f ? PV_Y : PV_YF, 0);
                if (p->k3 > 0.68f && rp < 0.68f)
                    pv_ell(hx, hy, rx * 0.32f, rx * 0.09f, PV_YD, 0);
            } else if (ph < 0.68f) {
                pv_psetf(hx, hy, PV_W_C);
            }
        }
    }
    /* Note-triggered splash burst: fresh raindrops strike & launch expanding puddle rings on each note */
    if (p->age < 0.75f) {
        int nb = 3 + pv_irnd(p->k1 * 3.0f);
        for (i = 0; i < nb; i++) {
            float sAge = p->age - (float)i * 0.045f;
            if (sAge >= 0.0f && sAge < 0.58f) {
                float ph = sAge * (1.0f / 0.58f);
                int32_t seed = (int32_t)p->atk * 29 + i * 53;
                float hx = 28.0f + pv_hash(seed + 1) * 184.0f;
                float hy = 115.0f + pv_hash(seed + 7) * 26.0f;
                if (ph < 0.22f) {
                    float u = ph * (1.0f / 0.22f);
                    float my = pv_lerp(24.0f, hy, u);
                    float mx = hx - tilt * 0.55f * (1.0f - u);
                    pv_linef(mx - tilt * 0.06f, my - 7.0f, mx, my, PV_W_C);
                } else {
                    float rp = (ph - 0.22f) * (1.0f / 0.78f);
                    if (p->k4 > 0.12f && rp < 0.40f)
                        pv_linef(hx, hy, hx, hy - (4.0f + p->k4 * 14.0f) * (1.0f - rp * 2.2f), PV_W_C);
                    if (p->k3 >= 0.05f) {
                        float rx = 4.0f + rp * (16.0f + p->k3 * 30.0f);
                        pv_ell(hx, hy, rx, rx * 0.26f, rp < 0.35f ? PV_W_C : (rp < 0.72f ? PV_Y : PV_YD), 0);
                        if (p->k3 > 0.35f && rp < 0.75f)
                            pv_ell(hx, hy, rx * 0.55f, rx * 0.14f, rp < 0.40f ? PV_Y : PV_YF, 0);
                    } else if (rp < 0.25f) {
                        pv_psetf(hx, hy, PV_W_C);
                    }
                }
            }
        }
    }
}

/* =================================================== 12. PLAITY BASS DR === */
/* Real-World 3/4 Acoustic Bass Drum: sleek single-pixel 48-seg laminated wood counterhoops,
 * 3D-projected claw-hook tension lugs & rods, telescoping kick spurs, clean solid resonant head
 * with muffler ring, K4 SYNTH 808 sine sweep overlay, and 4-tier BRIGHT luminance. */
/* Subtle brightness-preserving tint toward Flare Solar Yellow as amt rises 0..1 (K4 SYNTH on Bass Drum & Snare). */
static PV_NOINLINE uint16_t pv_tint_green(uint16_t c, float amt)
{
    int a = pv_irnd(fm_clampf(amt, 0.0f, 1.0f) * 165.0f);
    int r, g, b, m, tr, tg, tb;
    if (a <= 4) return c;
    r = ((c >> 11) & 31) * 255 / 31;
    g = ((c >> 5) & 63) * 255 / 63;
    b = (c & 31) * 255 / 31;
    m = r;
    if (g > m) m = g;
    if (b > m) m = b;
    tr = (m * 255) >> 8;
    tg = (m * 224) >> 8;
    tb = (m * 72) >> 8;
    r += ((tr - r) * a) >> 8;
    g += ((tg - g) * a) >> 8;
    b += ((tb - b) * a) >> 8;
    return RGB(r, g, b);
}

static void pv_bass_dr(const pv_ctx_t *p)
{
    enum { N_ARC = 24, N_RIM = 48 };
    /* 4 luminance tiers driven by K1 BRIGHT: [0]=rim, [1]=wood hoop, [2]=shell, [3]=lugs, [4]=rods/sheen, [5]=muffler */
    static const uint16_t BPAL[4][6] = {
        { RGB(74, 58, 22),   RGB(46, 36, 14),  RGB(44, 44, 50),   RGB(60, 56, 58),  RGB(28, 28, 34),  RGB(22, 20, 18) },
        { RGB(152, 112, 24), RGB(86, 62, 12),  RGB(76, 76, 84),   RGB(112, 96, 56), RGB(44, 42, 46),  RGB(34, 32, 30) },
        { RGB(255, 184, 0),  RGB(130, 92, 0),  RGB(112, 108, 98), RGB(188, 146, 42),RGB(68, 66, 64),  RGB(46, 44, 40) },
        { RGB(240, 232, 216),RGB(255, 184, 0), RGB(164, 158, 144),RGB(255, 184, 0), RGB(108, 104, 96),RGB(64, 58, 44) }
    };
    static const float LUG_A[4] = { 2.18f, 2.78f, 3.50f, 4.10f };
    float ry = 43.0f + p->k3 * 7.0f, rx = ry * 0.72f;
    float depth = 34.0f + p->k2 * 42.0f;
    float fx = 122.0f + depth * 0.42f, bx = fx - depth, cy = 76.0f;
    float hoopW = 4.0f;
    float flex = p->hit * (2.0f + p->k3 * 3.5f);
    float fuzz = p->hit * (1.8f + p->k1 * 2.8f + p->k3 * 1.4f);
    int bTier = (p->k1 < 0.25f) ? 0 : ((p->k1 < 0.52f) ? 1 : ((p->k1 < 0.78f) ? 2 : 3));
    int hTier = (p->hit > 0.30f && bTier < 3) ? (bTier + 1) : bTier;
    const uint16_t *bp = BPAL[bTier];
    const uint16_t *hp = BPAL[hTier];
    /* K4 SYNTH subtly tints focal accents (lugs, muffler ring, and head resonance waves) while shell/hoops stay acoustic */
    uint16_t lugCol = pv_tint_green(bp[3], p->k4);
    uint16_t mufCol = pv_tint_green(bp[5], p->k4);
    uint16_t wCol0  = pv_tint_green(hp[0], p->k4);
    uint16_t wCol1  = pv_tint_green(bp[1], p->k4);
    int16_t backX[N_ARC + 1], backY[N_ARC + 1], silX[N_ARC + 3], silY[N_ARC + 3];
    int16_t rimX[N_RIM], rimY[N_RIM];
    int16_t topSX[2], topSY[2], botSX[2], botSY[2];
    int i;

    for (i = 0; i <= N_ARC; i++) {
        float a = FM_PI * 0.5f + (float)i * (FM_PI / (float)N_ARC);
        backX[i] = silX[i] = (int16_t)pv_irnd(bx + pv_cos(a) * rx);
        backY[i] = silY[i] = (int16_t)pv_irnd(cy + pv_sin(a) * ry);
    }
    silX[N_ARC + 1] = (int16_t)pv_irnd(fx); silY[N_ARC + 1] = (int16_t)pv_irnd(cy - ry);
    silX[N_ARC + 2] = (int16_t)pv_irnd(fx); silY[N_ARC + 2] = (int16_t)pv_irnd(cy + ry);
    topSX[0] = (int16_t)pv_irnd(bx); topSY[0] = (int16_t)pv_irnd(cy - ry);
    topSX[1] = (int16_t)pv_irnd(fx); topSY[1] = topSY[0];
    botSX[0] = (int16_t)pv_irnd(bx); botSY[0] = (int16_t)pv_irnd(cy + ry);
    botSX[1] = (int16_t)pv_irnd(fx); botSY[1] = botSY[0];
    for (i = 0; i < N_RIM; i++) {
        float a = (float)i * (FM_TWO_PI / (float)N_RIM);
        rimX[i] = (int16_t)pv_irnd(fx + pv_cos(a) * rx);
        rimY[i] = (int16_t)pv_irnd(cy + pv_sin(a) * ry);
    }

    /* 1. Modal A Pure Ghost Blur behind shell silhouettes & front hoop (off at dark BRIGHT tier 0) */
    if (bTier > 0 && fuzz > 0.45f) {
        int layers = p->hit > 0.25f ? 3 : 2;
        int hot = (bTier >= 2 && p->hit > 0.35f);
        pv_blur_poly_ex(topSX, topSY, 2, 0, p->t, fuzz * 0.80f, layers, 0, hot, 0);
        pv_blur_poly_ex(botSX, botSY, 2, 0, p->t + 0.4f, fuzz * 0.80f, layers, 0, hot, 0);
        pv_blur_poly_ex(rimX, rimY, N_RIM, 1, p->t, fuzz * 0.85f, layers, 0, hot, 0);
    }

    /* 2. Opaque 3D cylindrical wooden shell + rear/front laminated wood counterhoop collars */
    pv_fill_poly(silX, silY, N_ARC + 3, PV_BG, PV_BG);
    /* Subtle overhead wood shell horizontal lacquer highlight along upper cylinder wall */
    {
        float yTop = cy - ry * 0.62f;
        float xOffT = pv_sqrt(1.0f - 0.62f * 0.62f) * rx;
        pv_linef(bx - xOffT + hoopW + 2.0f, yTop, fx - xOffT - hoopW - 2.0f, yTop, bp[4]);
    }
    /* Rear wood counterhoop (outer edge + 4px inner collar step) */
    pv_poly(backX, backY, N_ARC + 1, bp[1], 0);
    pv_poly_off(backX, backY, N_ARC + 1, pv_irnd(hoopW), 0, bp[4], 0);
    /* Front wood counterhoop back-collar (narrow 4px 3D wood band behind the crisp 1px front rim) */
    pv_poly_off(backX, backY, N_ARC + 1, pv_irnd(depth - hoopW), 0, hp[1], 0);
    /* Crisp top & bottom shell edges (highlighted over the 4px wood hoops) */
    pv_line(topSX[0], topSY[0], topSX[1], topSY[1], bp[2]);
    pv_line(botSX[0], botSY[0], botSX[1], botSY[1], bp[2]);
    pv_line(topSX[1] - pv_irnd(hoopW), topSY[1], topSX[1], topSY[1], hp[1]);
    pv_line(botSX[1] - pv_irnd(hoopW), botSY[1], botSX[1], botSY[1], hp[1]);

    /* 3. Exact 3D-projected claw-hook tension lugs & thin tension rods around the visible shell */
    for (i = 0; i < 4; i++) {
        float ca = pv_cos(LUG_A[i]), sa = pv_sin(LUG_A[i]);
        int32_t yL = pv_irnd(cy + sa * ry);
        int32_t xR = pv_irnd(bx + ca * rx);
        int32_t xF = pv_irnd(fx + ca * rx);
        int32_t xM = (xR + xF) / 2;
        pv_line(xR + 2, yL, xF - 2, yL, bp[4]);
        pv_fillbox(xM - 4, yL - 1, 9, 3, PV_BG, lugCol);
        pv_box(xR + 1, yL - 1, 3, 3, lugCol);
        pv_box(xF - 3, yL - 1, 3, 3, lugCol);
    }

    /* 4. Crisp 48-seg single-pixel front hoop + clean solid dark resonant head + muffler ring */
    pv_fill_poly(rimX, rimY, N_RIM, PV_BG, hp[0]);
    pv_ell(fx, cy, rx * 0.85f, ry * 0.85f, mufCol, 0);

    /* Concentric head resonance waves launched outward from center on strike */
    {
        float cxW = fx + flex * 0.28f;
        float dur = 0.34f + p->k2 * 0.50f;
        int nR = 2 + pv_irnd(p->k2 * 2.0f), r;
        for (r = 0; r < nR; r++) {
            float rAge = p->age - (float)r * 0.08f;
            if (rAge >= 0.0f && rAge < dur) {
                float ph = rAge / dur, ip = 1.0f - ph;
                float sc = 0.10f + (1.0f - ip * ip) * (0.46f + p->k2 * 0.34f);
                uint16_t rc = ph < 0.25f ? wCol0 : (ph < 0.60f ? wCol1 : mufCol);
                pv_ell(cxW, cy, rx * sc, ry * sc, rc, 0);
            }
        }
        /* Subtle impact glow at center only during active strike */
        if (p->hit > 0.12f)
            pv_ell(cxW, cy, rx * (0.08f + p->k3 * 0.09f), ry * (0.08f + p->k3 * 0.09f), wCol0, 0);
    }
}

/* ===================================================== 13. PLAITY SNARE === */
/* Native 1:1 Transparent 3D Acrylic Snare Drum in Flare's right viewport (no pixel shrink!):
 * crisp AA flanged 3D counterhoops, clear shell showing 6 cleanly separated coiled snare wires
 * & brass end-plate attachments, sculpted throw-off strainer, subtle top-rim ghost blur,
 * K4 SYNTH Flare Solar Yellow tint on wires & ripples, and crisp batter-head ripple waves. */
static void pv_snare(const pv_ctx_t *p)
{
    enum { N_RIM = 40, N_HALF = 20, N_WIRES = 6, N_SEG = 24 };
    const float cx = 148.0f;
    const float cy = 73.0f;
    const float rx = 56.0f, ry = 17.0f;
    float depth = 34.0f + p->k1 * 18.0f;
    int32_t it = pv_irnd(cy - depth * 0.5f - 2.0f);
    int32_t ib = it + pv_irnd(depth);
    int32_t im = (it + ib) >> 1;
    float topY = (float)it, botY = (float)ib, midY = (float)im;
    float la = -0.85f + p->k3 * 1.15f;
    float wireBuzz = (p->k3 > 0.05f && p->hit > 0.01f) ? (p->hit * (0.7f + p->k3 * 2.2f)) : 0.0f;
    float fuzz = p->hit * (1.1f + p->k2 * 0.75f);
    int32_t icx = pv_irnd(cx), xL = pv_irnd(cx - rx), xR = pv_irnd(cx + rx);
    int32_t plateL = icx - 38, plateR = icx + 32; /* 6 px wide brass end-plates */
    int16_t topX[N_RIM], topYpts[N_RIM], botFX[N_HALF + 1], botFY[N_HALF + 1];
    /* K4 SYNTH subtly tints only the vibrating snare wires & head ripples; shell & hardware stay Flare orange/grey */
    uint16_t cW  = pv_tint_green(PV_W_C, p->k4);
    uint16_t cY  = pv_tint_green(PV_Y,   p->k4);
    uint16_t cYD = pv_tint_green(PV_YD,  p->k4);
    uint16_t cYF = pv_tint_green(PV_YF,  p->k4);
    uint16_t cD  = pv_tint_green(PV_D,   p->k4);
    uint16_t rimCol, silCol;
    uint8_t prev_aa = pv_aa_on, prev_vp = pv_vp_on;
    int w, i, nRings;

    pv_aa_on = 1u;
    pv_vp_on = 0u;

    for (i = 0; i < N_RIM; i++) {
        float a = (float)i * (FM_TWO_PI / (float)N_RIM);
        topX[i] = (int16_t)pv_irnd(cx + pv_cos(a) * rx);
        topYpts[i] = (int16_t)pv_irnd(topY + pv_sin(a) * ry);
    }
    for (i = 0; i <= N_HALF; i++) {
        float a = (float)i * (FM_PI / (float)N_HALF);
        botFX[i] = (int16_t)pv_irnd(cx + pv_cos(a) * rx);
        botFY[i] = (int16_t)pv_irnd(botY + pv_sin(a) * ry);
    }

    /* 1. Subtle batter-rim ghost blur on strike (keep cylinder walls & bottom hoop razor sharp) */
    if (fuzz > 0.35f) {
        pv_blur_poly_ex(topX, topYpts, N_RIM, 1, p->t, fuzz, 2, 0, p->hit > 0.35f, 0);
    }

    /* 2. Crisp transparent 3D cylinder: faint rear bottom ellipse */
    silCol = p->hit > 0.40f ? PV_Y : PV_GR;
    rimCol = (p->hit > 0.30f) ? PV_W_C : PV_Y;
    pv_ell(cx, botY, rx, ry, PV_L, 0);

    /* 3. Cleanly separated 6-wire coiled snare bed & twin brass end-plate attachments */
    {
        int16_t xs[N_SEG + 1];
        float envW[N_SEG + 1], coil[N_SEG + 1];
        float wireX0 = (float)(plateL + 6);
        float wireSpan = (float)(plateR - (plateL + 6));
        float coilAmp = 0.42f + p->k3 * 0.36f;
        /* Snare attachment ribbons linking brass end-plates to the left butt plate & right strainer */
        pv_line(xL, ib - 3, plateL, ib - 3, PV_YD); pv_line(xL, ib + 3, plateL, ib + 3, PV_YD);
        pv_line(plateR + 6, ib - 3, xR, ib - 3, PV_YD); pv_line(plateR + 6, ib + 3, xR, ib + 3, PV_YD);
        pv_fillbox(plateL, ib - 8, 6, 17, PV_YD, PV_Y);
        pv_fillbox(plateR, ib - 8, 6, 17, PV_YD, PV_Y);
        for (i = 0; i <= N_SEG; i++) {
            float u = (float)i * (1.0f / (float)N_SEG);
            xs[i] = (int16_t)pv_irnd(wireX0 + u * wireSpan);
            envW[i] = pv_sin(u * FM_PI) * wireBuzz;
            coil[i] = pv_sin(u * FM_TWO_PI * 10.0f) * coilAmp;
        }
        for (w = 0; w < N_WIRES; w++) {
            float wy = botY - 6.75f + (float)w * 2.70f;
            int16_t ys[N_SEG + 1], gy[N_SEG + 1];
            uint16_t wCol = (p->k3 < 0.08f) ? cD
                          : ((p->hit > 0.30f || (p->k3 > 0.70f && (w & 1) == 0)) ? cW : (p->k3 > 0.35f ? cY : cYD));
            float wPh = p->t * (34.0f + (float)w * 5.1f) + (float)w * 1.4f;
            float wStep = FM_TWO_PI * (1.0f + p->k3 * 2.4f) * (1.0f / (float)N_SEG);
            for (i = 0; i <= N_SEG; i++) {
                float vib = (wireBuzz > 0.0f) ? (pv_sin(wPh + (float)i * wStep) * envW[i]) : 0.0f;
                ys[i] = (int16_t)pv_irnd(wy + coil[i] + vib);
                gy[i] = (int16_t)pv_irnd(wy + coil[i] - vib * 0.80f);
            }
            if (wireBuzz > 0.75f) pv_poly(xs, gy, N_SEG + 1, cYF, 0);
            pv_poly(xs, ys, N_SEG + 1, wCol, 0);
        }
    }

    /* 4. Crisp front cylinder walls + flanged bottom counterhoop (double lip) */
    pv_poly_off(botFX, botFY, N_HALF + 1, 0, -3, PV_D, 0);
    pv_poly(botFX, botFY, N_HALF + 1, silCol, 0);
    pv_line(xL, it, xL, ib, silCol);
    pv_line(xR, it, xR, ib, silCol);

    /* 5. Left butt plate + sculpted side throw-off strainer & lever */
    pv_fillbox(xL - 4, im - 5, 4, 11, PV_BG, PV_YD);
    pv_fillbox(xR - 1, im - 8, 6, 17, PV_BG, PV_Y);
    pv_line(xR + 2, im - 6, xR + 2, im + 6, PV_YD);
    pv_linef((float)(xR + 5), midY, (float)(xR + 5) + pv_cos(la) * 14.0f, midY + pv_sin(la) * 14.0f, PV_W_C);
    pv_circ((float)(xR + 5) + pv_cos(la) * 14.0f, midY + pv_sin(la) * 14.0f, 1.4f, PV_Y, 1);

    /* 6. Flanged 3D top counterhoop + crisp opaque batter head skin + note-triggered ripple waves */
    pv_poly_off(botFX, botFY, N_HALF + 1, 0, pv_irnd(topY - botY) + 3, PV_YD, 0);
    pv_fill_poly(topX, topYpts, N_RIM, PV_BG, rimCol);
    pv_ell(cx, topY, rx - 3.5f, ry - 1.5f, p->hit > 0.45f ? PV_Y : PV_D, 0);
    nRings = 1 + pv_irnd(p->k2 * 3.0f);
    {
        float dur = 0.32f + p->k2 * 0.58f;
        float maxSc = 0.42f + p->k2 * 0.48f;
        for (i = 0; i < nRings; i++) {
            float age = p->age - (float)i * 0.075f;
            if (age >= 0.0f && age < dur) {
                float ph = age / dur, ip = 1.0f - ph;
                float sc = 0.08f + (1.0f - ip * ip) * maxSc;
                uint16_t rCol = ph < 0.22f ? cW : (ph < 0.58f ? cY : (ph < 0.84f ? cYD : PV_L));
                pv_ell(cx, topY, rx * sc, ry * sc, rCol, 0);
            }
        }
    }
    if (p->hit > 0.15f) pv_ell(cx, topY, 8.5f + p->k1 * 10.0f, 2.8f + p->k1 * 2.8f, cW, 0);

    pv_aa_on = prev_aa;
    pv_vp_on = prev_vp;
}

/* ==================================================== 14. PLAITY HI-HAT === */
/* Picked Style B: Hand-Hammered Smoked-Bronze Jazz Hi-Hats + Subtle Rim Blur + Static K4 RING lathe grooves */
static void pv_hihat(const pv_ctx_t *p)
{
    const uint16_t COL_BRZ_HI  = RGB(172, 126, 22); /* warm smoked bronze upper rim */
    const uint16_t COL_BRZ_MID = RGB(114, 82, 14);  /* aged bronze midtone */
    const uint16_t COL_BRZ_LO  = RGB(74, 52, 8);    /* dark bronze lower cymbal & lathe grooves */
    const uint16_t COL_FILL    = RGB(14, 10, 4);    /* deep dark cymbal body */
    float halfW = 52.0f + p->k1 * 42.0f; /* TIMBRE scales cymbal diameter 104..188 px */
    float xL = PV_CX - halfW, wTot = halfW * 2.0f;
    float gap = 3.0f + p->k2 * 24.0f, arch = 5.5f + p->k3 * 8.5f, bellH = 4.5f + p->k3 * 4.0f;
    float tiltB = (p->k3 - 0.5f) * 9.0f, yT = 98.0f - gap;
    float fuzz = p->hit * (1.15f + p->k2 * 0.75f);
    int16_t bx[42], by[42], tx[50], ty[50];
    int i, dimples = 8 + pv_irnd(p->k1 * 44.0f);

    for (i = 0; i <= 20; i++) {
        float u = (float)i * 0.05f, d = fm_fabsf(u - 0.5f) * 2.0f, q = 1.0f - d * d, tl = (u - 0.5f) * tiltB;
        bx[i] = bx[41 - i] = (int16_t)pv_irnd(xL + u * wTot);
        by[i] = (int16_t)pv_irnd(98.0f - q * 4.5f + tl);
        by[41 - i] = (int16_t)pv_irnd(98.0f + q * arch * 0.72f + tl);
    }
    for (i = 0; i <= 24; i++) {
        float u = (float)i * (1.0f / 24.0f), d = fm_fabsf(u - 0.5f) * 2.0f, q = 1.0f - d * d, bd = d * 4.2f;
        tx[i] = tx[49 - i] = (int16_t)pv_irnd(xL + u * wTot);
        ty[i] = (int16_t)pv_irnd(yT - q * arch - pv_exp(-bd * bd) * bellH);
        ty[49 - i] = (int16_t)pv_irnd(yT + q * 8.0f);
    }

    pv_line(120, 14, 120, pv_irnd(yT - arch - bellH - 3.0f), PV_D);
    pv_line(120, pv_irnd(98.0f + arch * 0.65f), 120, 148, PV_D);

    /* Subtle stationary ghost edge blur on strike (no whole-body bounce, no bright white flash) */
    if (fuzz > 0.25f) {
        pv_blur_poly(bx, by, 42, 1, p->t + 0.7f, fuzz * 0.55f, 1, 0, 0);
        pv_blur_poly(tx, ty, 50, 1, p->t, fuzz, 2, 0, 0);
    }

    pv_fill_poly(bx, by, 42, COL_FILL, COL_BRZ_LO);
    pv_fill_poly(tx, ty, 50, COL_FILL, p->hit > 0.35f ? PV_Y : COL_BRZ_HI);
    /* Shimmer/hammer grains: k1 increases grain count, k2 sweeps grains from inner bell (low) out to rim (high) */
    for (i = 0; i < dimples; i++) {
        float side = (i & 1) ? 1.0f : -1.0f;
        float h1 = pv_hash(i * 17 + 3), h2 = pv_hash(i * 29 + 7);
        float rMin = 0.06f + p->k2 * 0.42f;
        float rMax = 0.40f + p->k2 * 0.56f;
        float d = rMin + h1 * (rMax - rMin);
        float gx = PV_CX + side * d * halfW;
        float topEdge = yT - (1.0f - d * d) * arch;
        float botEdge = yT + (1.0f - d * d) * 6.5f;
        float gy = pv_lerp(topEdge + 1.5f, botEdge - 1.5f, h2);
        uint16_t col = ((i % 4 == 0) && (p->hit > 0.25f)) ? PV_Y
                     : (d > 0.48f ? COL_BRZ_HI : COL_BRZ_MID);
        pv_psetf(gx, gy, col);
        if (p->k1 > 0.30f && (i & 1) == 0) pv_psetf(gx + side, gy, col);
    }
    pv_ell(PV_CX, yT - arch - 1.5f, 11.0f + p->k1 * 6.0f, 3.2f, p->hit > 0.35f ? PV_Y : COL_BRZ_HI, 0);

    /* K4 RING: static concentric metallic lathe grooves textured onto the upper cymbal bell & bow */
    if (p->k4 > 0.14f) {
        int nRing = 1 + (p->k4 > 0.38f ? 1 : 0) + (p->k4 > 0.62f ? 1 : 0) + (p->k4 > 0.84f ? 1 : 0);
        for (i = 0; i < nRing; i++) {
            float d = 0.30f + (float)i * 0.16f;
            float rr = d * halfW;
            float cyH = yT - (1.0f - d * d) * arch * 0.85f;
            float ryH = 2.6f + d * 4.4f;
            uint16_t rc = (i == 0 && (p->hit > 0.35f || p->k4 > 0.75f)) ? COL_BRZ_HI : COL_BRZ_LO;
            pv_ell(PV_CX, cyH, rr, ryH, rc, 0);
        }
    }
}

/* ==================================================== 15. PLAITY SPEECH === */
static void pv_speech(const pv_ctx_t *p)
{
    static const int16_t HX[11] = {50, 54, 44, 52, 82, 124, 144, 148, 156, 144, 146};
    static const int16_t HY[11] = {146, 118, 72, 34, 16, 20, 40, 62, 72, 80, 86};
    float jaw = 2.5f + p->k2 * 9.0f + p->hit * 10.5f;
    float wavePh = 0.55f * p->t + 1.15f * p->tk[2];
    int16_t jx[4] = {144, 138, 114, 116};
    int16_t jy[4] = {0, 0, 114, 146};
    int nArcs = 2 + pv_irnd(p->k3 * 4.0f);
    float arcSpan = 0.34f + p->k3 * 0.48f;
    float arcReach = 34.0f + p->k3 * 46.0f + p->hit * 14.0f;
    float harmRip = p->k3 * 3.6f + p->k4 * 3.0f;
    float harmFreq = 3.0f + p->k3 * 7.0f + p->k4 * 6.0f;
    int i, j;
    jy[0] = (int16_t)pv_irnd(86.0f + jaw);
    jy[1] = (int16_t)pv_irnd(108.0f + jaw * 0.4f);
    /* 3D elliptical neck collar base + sculpted head profile + cranial contour depth line */
    pv_felle(83.0f, 144.0f, 34.0f, 5.5f, PV_BG, PV_GR);
    pv_ell(83.0f, 144.0f, 26.0f, 3.5f, PV_D, 0);
    pv_poly(HX, HY, 11, PV_GR, 0); pv_poly(jx, jy, 4, PV_GR, 0);
    /* Subtle 3D cranial highlight curve + temple ear-cup transducer */
    pv_line(56, 38, 84, 21, PV_D);
    pv_line(84, 21, 120, 25, PV_D);
    pv_felle(71.0f, 71.0f, 8.5f, 12.5f, PV_BG, PV_D);
    pv_ell(72.0f, 71.0f, 4.5f, 7.0f, PV_YD, 0);
    pv_pset(72, 71, p->hit > 0.30f ? PV_W_C : PV_Y);
    /* Visor eye bar in bevelled 3D frame: intensifies & widens slightly with HARM + note flash */
    {
        int32_t vx = 124 - pv_irnd(p->k3 * 4.0f), vw = 14 + pv_irnd(p->k3 * 7.0f);
        pv_box(vx - 1, 46, vw + 2, 7, PV_D);
        pv_rect(vx, 48, vw, 2, p->hit > 0.35f ? PV_W_C : (p->k3 > 0.65f ? PV_Y : PV_W_C));
        if (p->k3 > 0.45f || p->hit > 0.25f)
            pv_line(vx, 51, vx + vw - 1, 51, p->hit > 0.35f ? PV_Y : PV_YD);
    }
    /* Vocal tract formant ribs: HARM boosts resonant width, K4 RAW injects jagged glottal teeth */
    {
        int16_t gx[12], gy[12];
        for (i = 0; i < 12; i++) {
            float u = (float)i * (1.0f / 11.0f), ang = pv_lerp(FM_PI, FM_PI * 1.5f, u);
            float ca = pv_cos(ang), sa = pv_sin(ang), cx = 134.0f + ca * 52.0f, cy = 142.0f + sa * 56.0f;
            float formant = pv_sin(u * FM_TWO_PI * (1.0f + p->k3 * 2.0f) + p->k1 * 3.0f + p->tk[2] * 2.5f);
            float rad = (4.5f + p->k3 * 4.5f + p->hit * 3.0f) + formant * (2.5f + p->k1 * 3.5f + p->k3 * 3.5f) + u * jaw * 0.35f;
            float jig = ((i & 1) ? 1.0f : -1.0f) * p->k4 * (3.5f + p->hit * 3.0f);
            uint16_t rcol = (p->hit > 0.35f || (p->k3 > 0.60f && (i % 3) == 0)) ? PV_W_C
                          : (((i & 1) == 0 || p->k3 > 0.40f) ? PV_Y : PV_YD);
            pv_linef(cx - ca * rad, cy - sa * rad, cx + ca * rad, cy + sa * rad, rcol);
            gx[i] = (int16_t)pv_irnd(cx + ca * jig);
            gy[i] = (int16_t)pv_irnd(cy + sa * jig);
        }
        if (p->k4 > 0.10f)
            pv_poly(gx, gy, 12, p->k4 > 0.55f ? PV_W_C : PV_Y, 0);
    }
    /* Emitted speech waves: launched cleanly outward from mouth on each note played */
    for (i = 0; i < nArcs; i++) {
        float aAge = p->age - (float)i * 0.085f;
        if (aAge >= 0.0f && aAge < 0.62f) {
            float ph = aAge * (1.0f / 0.62f);
            float rad = 8.0f + ph * arcReach;
            float mx = 148.0f, my = 86.0f + jaw * 0.4f;
            uint16_t col = ph < 0.28f ? PV_W_C : (ph < 0.64f ? PV_Y : PV_YD);
            int16_t ax[17], ay[17];
            for (j = 0; j <= 16; j++) {
                float v = (float)j * (1.0f / 16.0f);
                float a = pv_lerp(-arcSpan, arcSpan, v);
                float env = pv_sin(v * FM_PI);
                float rMod = rad + pv_sin(v * FM_PI * harmFreq + wavePh * 5.0f + (float)i) * harmRip * env * (0.4f + 0.6f * ph);
                ax[j] = (int16_t)pv_irnd(mx + pv_cos(a) * rMod);
                ay[j] = (int16_t)pv_irnd(my + pv_sin(a) * rMod);
            }
            pv_poly(ax, ay, 17, col, 0);
        }
    }
}

/* ==================================================== 16. PLAITY VA VCF === */
/* Real 3D-perspective vacuum tube seated in a circular collar on a horizontal wood slab plinth */
static void pv_va_vcf(const pv_ctx_t *p)
{
    static const int16_t SLAB_X[4] = {44, 196, 218, 22};
    static const int16_t SLAB_Y[4] = {112, 112, 134, 134};
    int i, h, harms = 1 + (int)pv_floor(p->k1 * 6.0f);
    int litBars = pv_irnd(fm_clampf(p->k1 * 6.5f + p->hit * 2.5f, 0.0f, 8.0f));
    int hpfBars = (p->k4 > 0.08f) ? (1 + (int)pv_floor(p->k4 * 4.5f)) : 0;
    int nRes = (p->k3 < 0.14f) ? 0 : (1 + pv_irnd(p->k3 * 2.5f));
    int16_t xs[41], ys[41], xa[41];
    float swing = 9.0f + p->k1 * 10.0f + p->hit * 8.0f;

    /* 1. Horizontal 3D perspective wood slab plinth (top deck + bevelled front edge + subtle grain) */
    pv_fill_poly(SLAB_X, SLAB_Y, 4, PV_BG, PV_YD);
    for (i = 0; i < 3; i++)
        pv_line(39 - i * 5, 117 + i * 6, 201 + i * 5, 117 + i * 6, PV_YF);
    pv_fillbox(22, 134, 197, 11, PV_BG, PV_YD);
    pv_line(22, 134, 218, 134, p->hit > 0.35f ? PV_W_C : PV_Y);
    pv_line(25, 137, 215, 137, PV_YF);
    pv_line(25, 140, 215, 140, PV_L);
    pv_line(25, 142, 215, 142, PV_YF);
    /* Tiny brass deck corner screws */
    pv_pset(34, 129, PV_Y); pv_pset(35, 129, PV_YD);
    pv_pset(205, 129, PV_Y); pv_pset(206, 129, PV_YD);

    /* 2. Recessed circular socket mounting ring & raised cylindrical collar seated into the wood */
    pv_felle(PV_CX, 122.0f, 44.0f, 9.0f, PV_BG, p->hit > 0.25f ? PV_Y : PV_YD);
    pv_pset(81, 122, PV_Y); pv_pset(159, 122, PV_Y);
    pv_felle(PV_CX, 121.0f, 35.0f, 8.0f, PV_BG, PV_GR);
    pv_rect(85, 113, 71, 8, PV_BG);
    pv_line(85, 113, 85, 121, PV_GR);
    pv_line(155, 113, 155, 121, PV_GR);
    pv_ell(PV_CX, 113.0f, 35.0f, 8.0f, p->hit > 0.35f ? PV_Y : PV_GR, 0);

    /* 3. Subtle 3D perspective blown-glass envelope (slight upward taper + crown + evacuation tip) */
    pv_arc(PV_CX, 44.0f, 33.0f, FM_PI, FM_TWO_PI, PV_GR);
    pv_line(117, 12, 120, 7, PV_GR); pv_line(120, 7, 123, 12, PV_GR);
    pv_pset(119, 9, PV_W_C);
    pv_line(87, 44, 85, 113, PV_GR);
    pv_line(153, 44, 155, 113, PV_GR);
    /* Curved 3D glass specular highlights */
    pv_arc(PV_CX, 44.0f, 29.0f, FM_PI * 1.08f, FM_PI * 1.42f, PV_W_C);
    pv_line(91, 48, 89, 104, PV_D);
    pv_line(149, 50, 151, 102, PV_L);

    /* 4. Perspective internal mica spacer discs (flatter near top horizon, deeper ellipse near base) */
    pv_ell(PV_CX, 44.0f, 26.0f, 5.5f, PV_D, 0);
    pv_ell(PV_CX, 106.0f, 28.0f, 7.0f, PV_D, 0);

    /* 5. 3D anode side-plates + k1 (bottom-up LP) & K4 HPF (top-down HP) illuminated grid rungs */
    pv_line(95, 44, 94, 106, p->hit > 0.35f ? PV_Y : PV_YD);
    pv_line(97, 45, 96, 105, PV_YF);
    pv_line(145, 44, 146, 106, p->hit > 0.35f ? PV_Y : PV_YD);
    pv_line(143, 45, 144, 105, PV_YF);
    for (i = 0; i < 8; i++) {
        int32_t by = 100 - i * 7;
        int isHpf = (i >= 8 - hpfBars);
        uint16_t col = isHpf ? PV_W_C
                     : ((i < litBars) ? ((i >= 6 || p->hit > 0.45f) ? PV_W_C : PV_Y) : PV_L);
        pv_line(92, by, 98, by, col);
        pv_line(142, by, 148, by, col);
    }

    /* 6. HARM (k3) resonance halo rings + note-triggered expanding cathode pulse */
    for (i = 0; i < nRes; i++) {
        float sc = 0.45f + (float)i * 0.28f;
        uint16_t rCol = (i == 0) ? PV_YD : PV_YF;
        pv_ell(PV_CX, 75.0f, (10.0f + p->k3 * 16.0f) * sc, (15.0f + p->k3 * 17.0f) * sc, rCol, 0);
    }
    if (p->age < 0.52f) {
        float ph = p->age * (1.0f / 0.52f);
        pv_ell(PV_CX, 75.0f, 4.0f + ph * 22.0f, 7.0f + ph * 25.0f,
               ph < 0.30f ? PV_W_C : (ph < 0.65f ? PV_Y : PV_YD), 0);
    }

    /* 7. Filament waveform: MORPH (k2) sine->saw->pulse, TIMBRE (k1) harmonics, K4 HPF upper high-freq shimmer */
    for (i = 0; i <= 40; i++) {
        float u = (float)i * 0.025f;
        float ph = pv_frac(u * (1.5f + p->k3 * 2.0f) - p->t * 0.45f);
        float sineV = pv_sin(ph * FM_TWO_PI);
        float sawV = 1.0f - 2.0f * ph;
        float sqV = (ph < (0.20f + p->k1 * 0.55f)) ? 0.95f : -0.95f;
        float base = (p->k2 < 0.5f) ? pv_lerp(sineV, sawV, p->k2 * 2.0f)
                                    : pv_lerp(sawV, sqV, (p->k2 - 0.5f) * 2.0f);
        float harmSum = 0.0f;
        for (h = 2; h <= harms; h++)
            harmSum += pv_sin(ph * FM_TWO_PI * (float)h) * (0.45f / (float)h);
        float resRing = p->k3 * 0.65f * pv_sin(u * FM_TWO_PI * (5.0f + p->k3 * 4.0f) - p->t * 2.4f);
        float v = base + harmSum * p->k1 + resRing;
        float env = pv_sin(u * FM_PI);
        float sh = (v / (1.0f + 0.45f * fm_fabsf(v)));
        float hpEnv = pv_sin(u * FM_PI) * (1.0f - u * 0.85f);
        float hpOsc = pv_sin(u * FM_TWO_PI * (7.0f + p->k4 * 7.0f) - p->t * 5.2f);
        xs[i] = (int16_t)pv_irnd(PV_CX + sh * swing * env);
        xa[i] = (int16_t)pv_irnd(PV_CX + hpOsc * (4.0f + p->k4 * 12.0f) * hpEnv);
        ys[i] = (int16_t)pv_irnd(45.0f + u * 61.0f);
    }
    if (p->k4 > 0.08f) pv_poly(xa, ys, 41, p->k4 > 0.55f ? PV_W_C : PV_YD, 0);
    pv_poly(xs, ys, 41, p->hit > 0.30f ? PV_W_C : PV_Y, 0);
    pv_orb(PV_CX, 45.0f, 2.5f + p->k1 * 0.8f + p->hit * 0.8f + p->k4 * 0.9f, PV_W_C, PV_YD, p->hit > 0.30f || p->k4 > 0.55f);
    pv_orb(PV_CX, 106.0f, 2.5f + p->k1 * 0.8f + p->hit * 0.8f, PV_W_C, PV_YD, p->hit > 0.30f);
}

/* =================================================== 17. PLAITY PH DIST === */
/* Real 3D Extruded Optical Glass Prisms + Internal Refraction Sheen + 3D Fringe Receiver Slab */
static PV_NOINLINE void pv_draw_prism(float cx, float cy, float ang, int inv, uint16_t edgeCol, int lit)
{
    int16_t fx[3], fy[3], bx[3], by[3];
    const int16_t dx = 9, dy = -6;
    float base = inv ? (FM_PI * 0.5f) : (-FM_PI * 0.5f);
    int k;
    for (k = 0; k < 3; k++) {
        float a = base + ang + (float)k * (FM_TWO_PI / 3.0f);
        fx[k] = (int16_t)pv_irnd(cx + pv_cos(a) * 22.0f);
        fy[k] = (int16_t)pv_irnd(cy + pv_sin(a) * 22.0f);
        bx[k] = fx[k] + dx;
        by[k] = fy[k] + dy;
    }
    /* Rear glass face & 3D extrusion depth edges */
    pv_fill_poly(bx, by, 3, PV_BG, PV_D);
    for (k = 0; k < 3; k++) {
        int k1 = (k + 1) % 3;
        int16_t qx[4] = {fx[k], fx[k1], bx[k1], bx[k]};
        int16_t qy[4] = {fy[k], fy[k1], by[k1], by[k]};
        pv_fill_poly(qx, qy, 4, PV_BG, PV_D);
    }
    /* Front glass face: pure black glass interior + internal specular sheen & refraction caustic */
    pv_fill_poly(fx, fy, 3, PV_BG, edgeCol);
    pv_poly(bx, by, 3, PV_L, 1);
    for (k = 0; k < 3; k++) pv_line(fx[k], fy[k], bx[k], by[k], lit ? PV_GR : PV_D);
    pv_poly(fx, fy, 3, edgeCol, 1);
    /* Crisp diagonal glass facet reflection glint & internal refracted light path */
    pv_line((fx[0] * 3 + fx[1] * 2) / 5, (fy[0] * 3 + fy[1] * 2) / 5,
            (fx[0] * 2 + fx[2] * 3) / 5, (fy[0] * 2 + fy[2] * 3) / 5, lit ? PV_W_C : PV_YD);
    pv_line((fx[1] * 2 + fx[2]) / 3, (fy[1] * 2 + fy[2]) / 3,
            (fx[0] + fx[2] * 2) / 3, (fy[0] + fy[2] * 2) / 3, PV_D);
}

static void pv_ph_dist(const pv_ctx_t *p)
{
    static const uint16_t RAY_RAMP[7] = {
        RGB(56, 40, 0),    /* 0: deep dim amber */
        PV_YD,             /* 1: CR_YELLOW_DIM */
        RGB(165, 118, 0),  /* 2: mid gold */
        PV_Y,              /* 3: CR_YELLOW */
        RGB(255, 208, 92), /* 4: hot gold */
        RGB(248, 224, 168),/* 5: bright warm gold */
        PV_W_C             /* 6: CR_WHITE */
    };
    float shift = (10.0f + p->k2 * 24.0f) * 0.85f, p1y = PV_CY - shift, p2y = PV_CY + shift;
    float tilt = (p->k1 - 0.5f) * 0.55f;
    float pulseU = (p->age < 0.56f) ? (p->age * (1.0f / 0.56f)) : -1.0f;
    int n = 3 + pv_irnd(p->k3 * 4.0f), i, y;
    int p1Lit = (pulseU >= 0.16f && pulseU < 0.42f);
    int p2Lit = (pulseU >= 0.46f && pulseU < 0.72f);
    /* K4 SINE drives luminous intensity of the light rays and interference fringes on the wall */
    int b = pv_irnd(fm_clampf(p->k4, 0.0f, 1.0f) * 4.0f); /* 0..4 */
    uint16_t rayHi = RAY_RAMP[b + 2];
    uint16_t rayLo = RAY_RAMP[b];
    uint16_t rayLit = RAY_RAMP[b + 4 < 6 ? b + 4 : 6];
    pv_linef(12.0f, p1y - 4.0f, 64.0f, p1y - 4.0f, (pulseU >= 0.0f && pulseU < 0.34f) ? rayLit : rayHi);
    if (pulseU >= 0.0f && pulseU < 0.30f) {
        float u = pulseU * (1.0f / 0.30f);
        pv_orb(pv_lerp(14.0f, 65.0f, u), p1y - 4.0f, 2.6f, rayLit, rayHi, 1);
    }
    for (i = 0; i < n; i++) {
        float u = (float)i / (float)(n - 1) - 0.5f;
        float ym = p2y + u * (10.0f + p->k1 * 18.0f);
        float ye = p2y + u * (14.0f + p->k1 * 24.0f) - tilt * 14.0f;
        int midLit = (pulseU >= 0.25f && pulseU < 0.65f);
        int endLit = (pulseU >= 0.55f && pulseU < 1.0f);
        uint16_t baseCol = ((i & 1) == 0 ? rayHi : rayLo);
        uint16_t pulseCol = ((i & 1) == 0 ? rayLit : rayHi);
        pv_linef(86.0f, p1y + u * 8.0f, 134.0f, ym, midLit ? pulseCol : baseCol);
        pv_linef(154.0f, ym, 203.0f, ye, endLit ? pulseCol : baseCol);
        if (midLit && (i == 0 || i == n / 2 || i == n - 1)) {
            float m = (pulseU - 0.25f) * (1.0f / 0.40f);
            pv_psetf(pv_lerp(86.0f, 134.0f, m), pv_lerp(p1y + u * 8.0f, ym, m), PV_W_C);
        }
        if (endLit && (i == 0 || i == n / 2 || i == n - 1)) {
            float m = (pulseU - 0.55f) * (1.0f / 0.45f);
            pv_psetf(pv_lerp(154.0f, 203.0f, m), pv_lerp(ym, ye, m), PV_W_C);
        }
    }
    pv_draw_prism(74.0f, p1y, tilt, 1, p1Lit ? PV_W_C : PV_GR, p1Lit);
    pv_draw_prism(142.0f, p2y, -tilt, 0, p2Lit ? PV_W_C : PV_GR, p2Lit);
    /* 3D bevelled optical fringe receiver glass block */
    {
        static const int16_t TOP_X[4] = {203, 221, 226, 208};
        static const int16_t TOP_Y[4] = {30, 30, 26, 26};
        static const int16_t SID_X[4] = {221, 226, 226, 221};
        static const int16_t SID_Y[4] = {30, 26, 120, 124};
        pv_fill_poly(TOP_X, TOP_Y, 4, PV_BG, PV_D);
        pv_fill_poly(SID_X, SID_Y, 4, PV_BG, PV_D);
    }
    pv_fillbox(203, 30, 19, 95, PV_BG, (pulseU >= 0.65f) ? PV_W_C : PV_GR);
    for (y = 34; y <= 120; y += 3) {
        float v = pv_cos(((float)y - (p2y - tilt * 14.0f)) * (0.14f + p->k1 * 0.24f) + p->k2 * 4.0f + p->k3 * 2.5f) * 0.5f + 0.5f;
        float thresh = ((pulseU >= 0.62f) ? 0.26f : 0.46f) - p->k4 * 0.10f;
        if (v > thresh) {
            int fb = b + (v > 0.80f || pulseU >= 0.70f ? 3 : 1);
            if (fb > 6) fb = 6;
            pv_line(206, y, 218, y, RAY_RAMP[fb]);
        }
    }
}

/* =================================================== 18. PLAITY TERRAIN === */
static PV_NOINLINE float pv_terr_elev(const pv_ctx_t *p, float x, float z)
{
    float a = x + 22.0f, b = z + 8.0f, c = x - 28.0f, d = z - 14.0f;
    float swell = 1.0f + p->hit * 0.24f;
    float h = (pv_exp(-(a * a + b * b) * (1.0f / 1400.0f)) * (32.0f + p->k3 * 22.0f)
             + pv_exp(-(c * c + d * d) * (1.0f / 1200.0f)) * (24.0f + p->k3 * 18.0f)) * swell;
    /* K4 FOLD: wavefold mountain peaks into inverted caldera craters above fold threshold */
    if (p->k4 > 0.05f) {
        float th = 46.0f - p->k4 * 28.0f;
        if (h > th) {
            h = 2.0f * th - h;
            if (h < -6.0f) h = -12.0f - h;
        }
    }
    return -h;
}

static void pv_terrain(const pv_ctx_t *p)
{
    float rad = 22.0f + p->k1 * 44.0f, ox = (p->k2 - 0.5f) * 34.0f;
    float cz[36], qx[36], qy[36];
    float pa = p->t * 0.85f, orx = ox + pv_cos(pa) * rad, orz = pv_sin(pa) * rad;
    float ripR = (p->age < 0.65f) ? (4.0f + p->age * 105.0f) : -1.0f;
    int iz, ix, s;
    for (s = 0; s < 36; s++) {
        float a = (float)s * (FM_TWO_PI / 36.0f);
        float rx = ox + pv_cos(a) * rad, rz = pv_sin(a) * rad;
        pv_p3_t q = pv_proj3(rx, pv_terr_elev(p, rx, rz) + 21.0f, rz, PV_CX, PV_CY + 14.0f, 0.42f);
        cz[s] = rz; qx[s] = q.x; qy[s] = q.y;
    }
    for (iz = 0; iz < 12; iz++) {
        float z = pv_lerp(-82.0f, 82.0f, (float)iz * (1.0f / 11.0f));
        float zNext = z + (164.0f / 11.0f);
        int32_t baseY = pv_irnd(pv_proj3(-82.0f, 26.0f, z, PV_CX, PV_CY + 14.0f, 0.42f).y + 24.0f);
        int16_t xs[23], ys[23];
        for (ix = 0; ix <= 22; ix++) {
            float x = pv_lerp(-82.0f, 82.0f, (float)ix * (1.0f / 22.0f));
            pv_p3_t pr = pv_proj3(x, pv_terr_elev(p, x, z) + 22.0f, z, PV_CX, PV_CY + 14.0f, 0.42f);
            xs[ix] = (int16_t)pv_irnd(pr.x); ys[ix] = (int16_t)pv_irnd(pr.y);
            if (ix > 0) pv_occlude_seg(xs[ix - 1], ys[ix - 1], xs[ix], ys[ix], baseY);
        }
        pv_poly(xs, ys, 23, (iz & 1) ? PV_D : PV_YD, 0);
        for (s = 0; s < 36; s++) {
            int s1 = (s + 1 == 36) ? 0 : (s + 1);
            float zm = (cz[s] + cz[s1]) * 0.5f;
            if (zm >= z - 8.0f && zm <= zNext + 8.0f)
                pv_linef(qx[s], qy[s], qx[s1], qy[s1], p->hit > 0.35f ? PV_W_C : PV_Y);
        }
    }
    /* Note-triggered contour ripple expanding across the 3D terrain from the orb */
    if (ripR > 0.0f) {
        int16_t rxp[25], ryp[25];
        uint16_t rCol = p->age < 0.22f ? PV_W_C : (p->age < 0.46f ? PV_Y : PV_YD);
        for (s = 0; s <= 24; s++) {
            float a = (float)s * (FM_TWO_PI / 24.0f);
            float tx = fm_clampf(orx + pv_cos(a) * ripR, -82.0f, 82.0f);
            float tz = fm_clampf(orz + pv_sin(a) * ripR, -82.0f, 82.0f);
            pv_p3_t q = pv_proj3(tx, pv_terr_elev(p, tx, tz) + 20.0f, tz, PV_CX, PV_CY + 14.0f, 0.42f);
            rxp[s] = (int16_t)pv_irnd(q.x); ryp[s] = (int16_t)pv_irnd(q.y);
        }
        pv_poly(rxp, ryp, 25, rCol, 1);
    }
    {
        pv_p3_t rp = pv_proj3(orx, pv_terr_elev(p, orx, orz) + 20.0f, orz, PV_CX, PV_CY + 14.0f, 0.42f);
        pv_orb(rp.x, rp.y, 2.8f + p->hit * 1.8f, PV_W_C, PV_YD, 1);
    }
}

/* =================================================== 19. PLAITY STR MCH === */
static void pv_str_mch(const pv_ctx_t *p)
{
    static const float LCFG[3][6] = {
        {52.0f, 12.0f, 22.0f, 26.0f, 0.28f, 0.0f},
        {80.0f, 16.0f, 26.0f, 34.0f, 0.36f, 1.8f},
        {108.0f, 13.0f, 24.0f, 32.0f, 0.24f, 3.6f}
    };
    /* Realistic multi-peak polar mountain range silhouette */
    static const int16_t MX[17] = {
        0, 0, 18, 34, 48, 66, 82, 98, 118, 134, 152, 168, 186, 204, 224, 239, 239
    };
    static const int16_t MY[17] = {
        153, 142, 134, 139, 127, 136, 131, 142, 135, 123, 132, 128, 139, 130, 137, 141, 153
    };
    static const int16_t RX[9] = {18, 36, 56, 78, 108, 134, 160, 192, 224};
    static const int16_t RY[9] = {144, 138, 141, 137, 145, 136, 140, 138, 144};
    int nCur = 1 + (p->k3 > 0.28f ? 1 : 0) + (p->k3 > 0.62f ? 1 : 0);
    int step = 9 - (int)pv_floor(p->k1 * 5.0f);
    int chorusOn = (p->k4 > 0.14f);
    int s, li, x;
    if (step < 4) step = 4;
    for (s = 0; s < 20; s++) {
        uint16_t sc = ((s % 5) == 0) ? PV_GR : PV_D;
        pv_psetf(pv_hash(s * 17 + 1) * 239.0f, 4.0f + pv_hash(s * 31 + 3) * 72.0f, sc);
    }
    for (li = 0; li < nCur; li++) {
        int ci = (nCur == 1) ? 1 : li;
        uint16_t core = (ci == 2) ? PV_W_C : PV_Y;
        uint16_t mid  = (ci == 0) ? PV_YD : PV_Y;
        uint16_t tip  = PV_YF;
        float lh = LCFG[ci][2] + p->k1 * LCFG[ci][3];
        for (x = 6 + (ci * 2); x <= 234; x += step) {
            float u = (float)x * (1.0f / 240.0f);
            float envX = pv_sin(u * FM_PI);
            float fold = pv_sin(u * FM_TWO_PI * (1.1f + p->k2 * 1.8f) + p->t * LCFG[ci][4] + p->tk[1] * 0.35f + LCFG[ci][5]);
            float wisp = 0.55f + 0.45f * pv_sin(u * 17.0f + p->t * 0.7f + (float)ci * 2.1f);
            float jitter = (pv_hash(x * 7 + ci * 31) - 0.5f) * 6.0f;
            float by = LCFG[ci][0] + fold * LCFG[ci][1]
                     + pv_cos(u * FM_TWO_PI * 2.3f - p->t * 0.22f + (float)ci) * (5.0f + p->k3 * 7.0f)
                     + jitter;
            float rayH = (lh * wisp + p->hit * 10.0f) * (0.45f + 0.55f * envX);
            int32_t iby = pv_irnd(by);
            int32_t rt = pv_irnd(by - rayH);
            int32_t rm = pv_irnd(by - rayH * 0.52f);
            int32_t rc = pv_irnd(by - rayH * 0.22f);
            if (rayH < 7.0f) continue;
            if (rt < 8) rt = 8;
            if (rm < 8) rm = 8;
            if (rc < 8) rc = 8;
            /* Feathered vertical aurora ray: faint upper tip -> mid glow -> bright lower shimmer */
            pv_line(x, rm, x, rt, tip);
            pv_line(x, rc, x, rm, mid);
            pv_line(x, iby, x, rc, (p->hit > 0.35f && ci == 2) ? PV_W_C : core);
            /* K4 CHORUS: stereo-detuned twin doubled aurora shimmer ray */
            if (chorusOn) {
                int32_t dx = 2 + (p->k4 > 0.62f ? 1 : 0);
                int32_t dy = pv_irnd(pv_sin(u * 11.0f - p->t * 1.6f + (float)ci) * p->k4 * 6.0f);
                int32_t rt2 = rt + dy, iby2 = iby + dy;
                if (rt2 < 8) rt2 = 8;
                if (x + dx <= 236 && iby2 > rt2 + 4) {
                    pv_line(x + dx, (iby2 + rt2) / 2, x + dx, rt2, PV_YF);
                    pv_line(x + dx, iby2, x + dx, (iby2 + rt2) / 2, p->k4 > 0.65f ? PV_Y : PV_YD);
                }
            }
        }
    }
    pv_fill_poly(MX, MY, 17, PV_BG, PV_GR);
    pv_poly(RX, RY, 9, PV_L, 0);
}

/* ================================================== 20. PLAITY CHIPTUNE === */
/* Transforming Arcade Invader (K3 CHORD morphs across 8 iconic 2-frame sprites), live 8-step
 * pixel arpeggio staircase (K1 ARP: UP/DN/UD/RN x 1/2/4 oct), exact SuperSquareOscillator
 * PW-to-hard-sync waveform (K2 WAVE), and amplitude-scaled NES 16-step triangle bass (K4 BASS). */
static void pv_chiptune(const pv_ctx_t *p)
{
    static const uint16_t BODY[8][2][6] = {
        /* 0: Squid Scout */
        { {0x0F8,0x1FC,0x3FE,0x1FC,0x0A8,0x104}, {0x0F8,0x1FC,0x3FE,0x1FC,0x124,0x202} },
        /* 1: Classic Crab */
        { {0x104,0x088,0x1FC,0x3FE,0x5FD,0x104}, {0x104,0x489,0x5FD,0x7FF,0x3FE,0x088} },
        /* 2: Classic Octopus */
        { {0x0F8,0x3FE,0x7FF,0x7FF,0x18C,0x252}, {0x0F8,0x3FE,0x7FF,0x7FF,0x306,0x4A9} },
        /* 3: Winged Raider */
        { {0x471,0x6FB,0x7FF,0x3FE,0x0F8,0x124}, {0x070,0x1FC,0x3FE,0x7FF,0x6FB,0x489} },
        /* 4: Mystery UFO */
        { {0x0F8,0x3FE,0x7FF,0x7FF,0x3FE,0x124}, {0x0F8,0x3FE,0x7FF,0x7FF,0x3FE,0x272} },
        /* 5: Horned Boss */
        { {0x104,0x1FC,0x3FE,0x7FF,0x3FE,0x202}, {0x104,0x1FC,0x3FE,0x7FF,0x5FD,0x18C} },
        /* 6: Phantom Skull */
        { {0x1FC,0x3FE,0x3FE,0x3FE,0x1FC,0x154}, {0x1FC,0x3FE,0x3FE,0x3FE,0x154,0x1FC} },
        /* 7: Crowned Dreadnought */
        { {0x525,0x3FE,0x7FF,0x7FF,0x5FD,0x4D9}, {0x154,0x3FE,0x7FF,0x7FF,0x3FE,0x252} }
    };
    static const uint16_t EYES[8] = {0x088, 0x088, 0x104, 0x088, 0x124, 0x088, 0x088, 0x124};
    static const uint8_t RN_SEQ[8] = {1, 5, 2, 7, 0, 6, 3, 4};
    /* K3 CHORD selects the arcade invader form (0..7) */
    int idx = (int)pv_floor(p->k3 * 7.99f);
    /* K1 ARP selects pattern (0..11): dir = UP/DN/UD/RN, octSpan = 1/2/4 octaves */
    int arpPat = (int)pv_floor(p->k1 * 11.99f);
    int arpDir, arpRng, curStep, step, r, c, x, npt = 0, i;
    int32_t x0, y0;
    int16_t px[112], py1[112], py2[112];
    /* K2 WAVE exact SuperSquareOscillator slave ratio: PW (0..0.5) -> hard-sync 1x..5x (0.5..1.0) */
    float shape = p->k2 * 0.995f;
    float sRatio = (shape < 0.5f)
                 ? (0.51f + 0.98f * shape)
                 : (1.0f + 16.0f * (shape - 0.5f) * (shape - 0.5f));
    float bassAmp = (p->k4 < 0.04f) ? 0.0f : (1.5f + p->k4 * 9.0f);
    if (idx < 0) idx = 0;
    if (idx > 7) idx = 7;
    if (arpPat < 0) arpPat = 0;
    if (arpPat > 11) arpPat = 11;
    arpDir = arpPat / 3;
    arpRng = arpPat % 3; /* 0 -> 1 oct, 1 -> 2 oct, 2 -> 4 oct */
    curStep = (int)pv_floor(p->t * (p->hit > 0.08f ? 14.0f : 3.5f)) & 7;
    step = ((int)pv_floor(p->t * 1.4f) + (int)p->atk) & 1;

    /* 1. Subtle retro 8-bit starfield backdrop + left-margin 8-step ARP pitch staircase */
    for (i = 0; i < 10; i++) {
        int32_t sx = 186 + (int32_t)(pv_hash(i * 19 + idx * 7) * 42.0f);
        int32_t sy = 22 + (int32_t)(pv_hash(i * 31 + idx * 13) * 64.0f);
        pv_rect(sx, sy, 2, 2, ((i & 3) == 0 && p->hit > 0.2f) ? PV_Y : PV_L);
    }
    {
        float spanH = (arpRng == 0) ? 20.0f : ((arpRng == 1) ? 34.0f : 50.0f);
        float baseY = 54.0f + spanH * 0.5f;
        for (i = 0; i < 8; i++) {
            float lvl;
            int32_t ax = 12 + i * 6, ay;
            if (arpDir == 0)      lvl = (float)i * (1.0f / 7.0f);               /* UP */
            else if (arpDir == 1) lvl = (float)(7 - i) * (1.0f / 7.0f);         /* DN */
            else if (arpDir == 2) lvl = (i < 4 ? (float)i : (float)(7 - i)) * (1.0f / 3.0f); /* UD */
            else                  lvl = (float)RN_SEQ[i] * (1.0f / 7.0f);       /* RN */
            ay = pv_irnd(baseY - lvl * spanH);
            if (i == curStep) {
                pv_rect(ax, ay - 1, 4, 4, p->hit > 0.12f ? PV_W_C : PV_Y);
                pv_pset(ax + 1, ay + 4, PV_YD);
            } else {
                pv_rect(ax, ay, 4, 2, p->hit > 0.12f ? PV_YD : PV_D);
            }
        }
    }

    /* 2. Morphing Arcade Invader (K3 CHORD) centered cleanly between arp staircase & starfield */
    x0 = pv_irnd(84.0f + pv_sin(p->t * 0.42f) * 14.0f);
    y0 = pv_irnd(24.0f - p->hit * 7.0f);
    for (r = 0; r < 6; r++) {
        uint16_t row = BODY[idx][step][r], eye = (r == 2) ? EYES[idx] : 0u;
        for (c = 0; c < 11; c++) {
            uint16_t bit = (uint16_t)(1u << (10 - c));
            if (row & bit)
                pv_rect(x0 + c * 7, y0 + r * 7, 6, 6,
                        (eye & bit) ? PV_W_C
                                    : ((r == 0 || p->age < 0.10f) ? PV_W_C : PV_Y));
        }
    }

    /* 3. Note-triggered 8-bit pixel laser bolt fired down onto the SuperSquare wave ground */
    if (p->age < 0.44f) {
        float ph = p->age * (1.0f / 0.44f);
        int32_t bx = x0 + 38;
        if (ph < 0.72f) {
            float u = ph * (1.0f / 0.72f);
            int32_t by = pv_irnd(pv_lerp((float)(y0 + 44), 104.0f, u));
            pv_rect(bx - 1, by - 5, 3, 9, PV_W_C);
            pv_pset(bx, by - 7, PV_Y);
        } else {
            int32_t sp = pv_irnd((ph - 0.72f) * (1.0f / 0.28f) * 14.0f);
            pv_rect(bx - sp - 2, 108, 3, 3, PV_W_C);
            pv_rect(bx + sp,     108, 3, 3, PV_W_C);
            pv_rect(bx - sp / 2, 103 - sp / 2, 2, 2, PV_Y);
            pv_rect(bx + sp / 2, 103 - sp / 2, 2, 2, PV_Y);
        }
    }

    /* 4. Exact SuperSquareOscillator wave (K2 WAVE) + NES 16-step triangle sub-bass (K4 BASS) */
    for (x = 10; x <= 230 && npt < 111; x += 2) {
        float u = (float)(x - 10) * (1.0f / 220.0f);
        float mph = pv_frac(u * 2.0f - p->t * 0.24f);
        float sph = pv_frac(mph * sRatio);
        float ph2 = pv_frac(u * 2.0f - p->t * 0.16f);
        float tri = pv_floor((fm_fabsf(ph2 * 4.0f - 2.0f) - 1.0f) * 4.0f + 0.5f) * 0.25f;
        px[npt] = (int16_t)x;
        py1[npt] = (int16_t)(112 + (sph < 0.5f ? 10 : -10));
        py2[npt] = (int16_t)pv_irnd(137.0f + tri * bassAmp);
        npt++;
    }
    pv_poly(px, py2, npt, p->k4 > 0.65f ? PV_W_C : (p->k4 > 0.22f ? PV_Y : (p->k4 > 0.04f ? PV_YD : PV_L)), 0);
    pv_poly(px, py1, npt, (p->age > 0.26f && p->age < 0.46f) ? PV_W_C : PV_Y, 0);
}

/* ========================================== 21–23. PLAITY SIX-OP 1 / 2 / 3 === */
/* 16 iconic real-world star constellations: K3 PATCH dramatically reconfigures star positions & links
 * (with smooth celestial swoop across patches), K1 MOD energizes star-link conduits, K2 ENV drives
 * 3D parallax & primary star halos, K4 DRIVE supercharges star corona flares & fiery conduit glow. */
typedef struct {
    const char *name;
    int8_t x[7], y[7];
    uint8_t bright; /* bitmask of primary bright stars */
    uint8_t e[7];   /* edge pairs (a << 4) | b, 0xFF = none */
} pv_const_t;

static const pv_const_t PV_CONSTELLATIONS[16] = {
    /*  0 ORION */
    {"ORION",      {-42, 36,-18,  0, 18,-36, 42}, {-42,-36, -2,  0,  2, 42, 38},
     0x49u, {0x01u, 0x02u, 0x14u, 0x23u, 0x34u, 0x25u, 0x46u}},
    /*  1 URSA MAJOR (Big Dipper) */
    {"URSA MAJOR", {-86,-56,-26,  4,  8, 56, 72}, {-24,-34,-18, -8, 30, 34,-14},
     0x46u, {0x01u, 0x12u, 0x23u, 0x34u, 0x45u, 0x56u, 0x63u}},
    /*  2 CASSIOPEIA */
    {"CASSIOPEIA", {-84,-44, -4, 38, 84,-24, 60}, {-26, 24,-14, 28,-22,-40,  4},
     0x1Fu, {0x01u, 0x12u, 0x23u, 0x34u, 0x05u, 0x46u, 0xFFu}},
    /*  3 CYGNUS (Northern Cross) */
    {"CYGNUS",     {-30,  0, 38,-36,-76, 38, 80}, {-42, -2, 42, 22, 34,-24,-32},
     0x07u, {0x01u, 0x12u, 0x13u, 0x34u, 0x15u, 0x56u, 0xFFu}},
    /*  4 SCORPIUS */
    {"SCORPIUS",   {-74,-62,-26,  6, 44, 78, 66}, {-38, -8,-12, 16, 42, 28, -2},
     0x45u, {0x01u, 0x12u, 0x23u, 0x34u, 0x45u, 0x56u, 0x02u}},
    /*  5 LYRA (The Harp) */
    {"LYRA",       {-46,-74,-18, 24,  4, 48, 76}, {-38,-22,-14,-24, 34, 24, -8},
     0x31u, {0x01u, 0x02u, 0x23u, 0x35u, 0x54u, 0x42u, 0x36u}},
    /*  6 LEO (The Lion & Sickle) */
    {"LEO",        {-48,-72,-66,-36,-40, 26, 82}, {-42,-30, -8,-10, 26, -8, 18},
     0x54u, {0x01u, 0x12u, 0x23u, 0x34u, 0x35u, 0x56u, 0x46u}},
    /*  7 DRACO (The Dragon) */
    {"DRACO",      {-82,-58,-44,-68,-10, 38, 84}, {-16,-40,-14,  6, 26,-16, 24},
     0x23u, {0x01u, 0x12u, 0x23u, 0x30u, 0x24u, 0x45u, 0x56u}},
    /*  8 GEMINI (The Twins) */
    {"GEMINI",     {-48, 38,-34, 28,-58, 48,  0}, {-42,-36, -2,  2, 40, 42, -6},
     0x33u, {0x01u, 0x02u, 0x24u, 0x13u, 0x35u, 0x26u, 0x63u}},
    /*  9 CORONA BOREALIS */
    {"CORONA",     {-82,-64,-34,  0, 36, 66, 84}, {-24, 14, 34, 38, 28,  6,-26},
     0x49u, {0x01u, 0x12u, 0x23u, 0x34u, 0x45u, 0x56u, 0xFFu}},
    /* 10 PEGASUS (Great Square) */
    {"PEGASUS",    {-34, 32, 36,-30,-78,-84, 82}, {-30,-34, 26, 30,-20, 12, 36},
     0x0Fu, {0x01u, 0x12u, 0x23u, 0x30u, 0x04u, 0x45u, 0x26u}},
    /* 11 AQUILA (The Eagle) */
    {"AQUILA",     {  0,-18, 18,-78, 76,-42, 48}, { -8,-28, 12,-24, -6, 34, 38},
     0x07u, {0x10u, 0x02u, 0x03u, 0x04u, 0x25u, 0x26u, 0x35u}},
    /* 12 TAURUS (The Bull) */
    {"TAURUS",     {-16,-40,-66,-22, 48, 84, 72}, { 14,  0, 26, 36,-32,-40, 16},
     0x31u, {0x10u, 0x02u, 0x23u, 0x30u, 0x14u, 0x45u, 0x06u}},
    /* 13 CRUX (Southern Cross & Pointers) */
    {"CRUX",       {-38,-46,-74, -4, 42, 78,-22}, {-40, 38, -6,  2, 24,  4,-18},
     0x33u, {0x01u, 0x23u, 0x45u, 0x06u, 0x63u, 0xFFu, 0xFFu}},
    /* 14 DELPHINUS (The Dolphin) */
    {"DELPHINUS",  { 14, 52, 78, 38, -6,-46,-82}, {-36,-42,-16, -8, 12, 34, 20},
     0x0Bu, {0x01u, 0x12u, 0x23u, 0x30u, 0x34u, 0x45u, 0x56u}},
    /* 15 AURIGA (The Charioteer) */
    {"AURIGA",     {-46, 26, 68, 22,-54,-78,-68}, {-38,-34,  4, 42, 22,-18,-42},
     0x0Bu, {0x01u, 0x12u, 0x23u, 0x34u, 0x40u, 0x05u, 0x56u}},
};

static int pv_sixop_const_idx(int bank, float k3)
{
    int pi = clampi((int)(k3 * 1.02f * 32.0f), 0, 31);
    return (pi * 7 + bank * 5) & 15;
}

static const char *pv_sixop_const_name(int bank, float k3)
{
    return PV_CONSTELLATIONS[pv_sixop_const_idx(bank, k3)].name;
}

static PV_NOINLINE void pv_six_op(const pv_ctx_t *p, int bank)
{
    static float sx_s[7], sy_s[7];
    static int8_t last_bank = -1;
    int pi = clampi((int)(p->k3 * 1.02f * 32.0f), 0, 31);
    int ci = (pi * 7 + bank * 5) & 15;
    const pv_const_t *c = &PV_CONSTELLATIONS[ci];
    int alt = (pi >= 16);
    float fx = alt ? -1.0f : 1.0f;
    float fy = (alt && (pi & 1)) ? -1.0f : 1.0f;
    float cx = 116.0f, cy = 88.0f;
    float sway = (0.06f + p->k2 * 0.14f) * pv_sin(p->t * (0.45f + p->k2 * 0.65f));
    float cs = pv_cos(sway), sn = pv_sin(sway);
    float px[7], py[7];
    int i;

    /* 1. Subtle deep-space background starfield */
    for (i = 0; i < 16; i++) {
        int32_t bx = 10 + (int32_t)(pv_hash(i * 37 + bank * 19 + ci * 7) * 220.0f);
        int32_t by = 24 + (int32_t)(pv_hash(i * 53 + bank * 11 + ci * 3) * 124.0f);
        int tw = ((int)(p->t * 3.0f + (float)i * 1.7f) & 3) == 0;
        pv_pset(bx, by, tw ? PV_D : PV_L);
    }

    /* 2. Target star coordinates + smooth celestial glide when K3 PATCH changes */
    for (i = 0; i < 7; i++) {
        float tx = (float)c->x[i] * fx;
        float ty = (float)c->y[i] * fy;
        float dz = (pv_hash(i * 17 + ci * 13 + pi * 5) - 0.5f) * 44.0f;
        float rx = tx * cs - dz * sn;
        float rz = tx * sn + dz * cs;
        float sc = 260.0f / (260.0f - rz);
        float gx = cx + rx * sc;
        float gy = cy + ty * sc;
        if (last_bank != bank) { sx_s[i] = gx; sy_s[i] = gy; }
        else { sx_s[i] += (gx - sx_s[i]) * 0.32f; sy_s[i] += (gy - sy_s[i]) * 0.32f; }
        px[i] = sx_s[i];
        py[i] = sy_s[i];
    }
    last_bank = (int8_t)bank;

    /* 3. Constellation link edges: K1 MOD + K4 DRIVE supercharge link conduits */
    for (i = 0; i < 7; i++) {
        uint8_t ev = c->e[i];
        int a, b;
        uint16_t lCol;
        if (ev == 0xFFu) continue;
        a = (int)(ev >> 4); b = (int)(ev & 0x0Fu);
        lCol = (p->k4 > 0.72f && p->hit > 0.20f) ? PV_W_C
             : ((p->hit > 0.38f || p->k1 > 0.78f || p->k4 > 0.45f) ? PV_Y
             : ((p->k1 > 0.32f || p->k4 > 0.18f) ? PV_YD : PV_D));
        if (p->k1 < 0.28f && p->hit < 0.20f && p->k4 < 0.20f)
            pv_dlinef(px[a], py[a], px[b], py[b], lCol);
        else
            pv_linef(px[a], py[a], px[b], py[b], lCol);
        if (p->k1 > 0.65f || p->k4 > 0.45f) {
            float su = pv_frac(p->t * (0.45f + p->k1 * 0.7f + p->k4 * 0.6f) + (float)i * 0.19f);
            pv_psetf(pv_lerp(px[a], px[b], su), pv_lerp(py[a], py[b], su), PV_W_C);
        }
        /* Note strike: glowing starlight packets race along every constellation link */
        if (p->age < 0.48f) {
            float u = p->age * (1.0f / 0.48f);
            if ((p->atk + (uint32_t)i) & 1u) u = 1.0f - u;
            pv_orb(pv_lerp(px[a], px[b], u), pv_lerp(py[a], py[b], u),
                   1.7f + p->k4 * 0.8f, PV_W_C, PV_Y, 0);
        }
    }
    if (alt) {
        int a = (pi & 3), b = (a + 3) % 7;
        pv_dlinef(px[a], py[a], px[b], py[b], PV_YF);
    }

    /* 4. Stars: K2 ENV halos + K4 DRIVE intensified diffraction flares & fiery saturation rings */
    for (i = 0; i < 7; i++) {
        int is_pri = (c->bright & (uint8_t)(1u << i)) != 0;
        float r = (is_pri ? 3.8f : 2.3f) + p->hit * (is_pri ? 1.8f : 0.7f) + p->k4 * (is_pri ? 1.1f : 0.4f);
        uint16_t sCol = is_pri ? ((p->hit > 0.25f || p->k4 > 0.55f) ? PV_W_C : PV_Y) : PV_W_C;
        if (is_pri) {
            float hr = 6.0f + p->k2 * 7.5f + p->hit * 4.0f + p->k4 * 4.5f;
            if (p->k4 > 0.12f || p->k2 > 0.45f || p->hit > 0.25f)
                pv_circ(px[i], py[i], hr, (p->k4 > 0.55f || p->hit > 0.30f) ? PV_Y : PV_YD, 0);
            if (bank == 1 || p->hit > 0.22f || p->k1 > 0.70f || p->k4 > 0.15f) {
                float sp = 5.5f + p->hit * 5.0f + p->k4 * 7.5f + (bank == 1 ? 2.5f : 0.0f);
                uint16_t spCol = (p->hit > 0.35f || p->k4 > 0.62f) ? PV_W_C : PV_Y;
                pv_linef(px[i] - sp, py[i], px[i] + sp, py[i], spCol);
                pv_linef(px[i], py[i] - sp, px[i], py[i] + sp, spCol);
                if (p->k4 > 0.52f) {
                    float dsp = sp * 0.58f;
                    pv_linef(px[i] - dsp, py[i] - dsp, px[i] + dsp, py[i] + dsp, PV_YD);
                    pv_linef(px[i] - dsp, py[i] + dsp, px[i] + dsp, py[i] - dsp, PV_YD);
                }
            }
        }
        pv_orb(px[i], py[i], r, sCol, p->k4 > 0.45f ? PV_Y : PV_YD,
               is_pri && (p->hit > 0.28f || p->k1 > 0.75f || p->k4 > 0.40f));
    }
}

static void pv_six_op_1(const pv_ctx_t *p) { pv_six_op(p, 0); }
static void pv_six_op_2(const pv_ctx_t *p) { pv_six_op(p, 1); }
static void pv_six_op_3(const pv_ctx_t *p) { pv_six_op(p, 2); }

/* =================================================== Top-Level Dispatch === */
static float pv_anim_t;
static float pv_tk[3];
static float pv_hit_env;
static float pv_note_age = 9.0f;
static float pv_last_note = 60.0f;
static uint32_t pv_last_ms;
static uint32_t pv_last_attacks;

static PV_NOINLINE float pv_begin_frame(float k[4], int clear_dirty, uint32_t *out_now)
{
    uint32_t now = plat_ms();
    float dt = pv_last_ms ? (float)(now - pv_last_ms) * 0.001f : (1.0f / 30.0f);
    float env = g_vviz.peak[last_trk];
    uint32_t atk = g_vviz.trig_cnt[last_trk];
    (void)clear_dirty;
    pv_last_ms = now;
    if (dt > 0.25f) dt = 0.25f;
    if (glo.visuals) dt = 0.0f;
    pv_anim_t += dt;
    if (pv_anim_t > 10000.0f) pv_anim_t -= 10000.0f;
    if (atk != pv_last_attacks) {
        pv_last_attacks = atk;
        pv_hit_env = 1.0f;
        pv_note_age = 0.0f;
    } else if (pv_note_age < 9.0f) {
        pv_note_age += dt;
    }
    if (g_vviz.note[last_trk] > 0.0f) pv_last_note = g_vviz.note[last_trk];
    pv_hit_env = (env > pv_hit_env) ? env : (pv_hit_env * fm_exp2f(-4.1f * dt));
    if (pv_hit_env < 0.005f) pv_hit_env = 0.0f;
    if (out_now) *out_now = now;
    if (k) fl_sel_osc_k_now(k);
    return dt;
}

static void draw_plaity_viz(int mch)
{
    float k[4];
    uint32_t now;
    int i;
    float dt = pv_begin_frame(k, 0, &now);
    pv_ctx_t p;

    for (i = 0; i < 3; i++) {
        pv_tk[i] += dt * k[i];
        if (pv_tk[i] > 10000.0f) pv_tk[i] -= 10000.0f;
        p.tk[i] = pv_tk[i];
    }
    p.k1 = k[0]; p.k2 = k[1]; p.k3 = k[2]; p.k4 = k[3];
    p.t = pv_anim_t; p.hit = pv_hit_env; p.age = pv_note_age; p.note = pv_last_note; p.atk = pv_last_attacks;
    switch (mch) {
    case MCH_PL_VA:       pv_virt_an(&p);   break;
    case MCH_PL_WAVSHP:   pv_wavshp(&p);    break;
    case MCH_PL_FM:       pv_fm(&p);        break;
    case MCH_PL_GRAIN:    pv_grain(&p);     break;
    case MCH_PL_WAVTBL:   pv_wavtbl(&p);    break;
    case MCH_PL_STRING:   pv_string(&p);    break;
    case MCH_PL_SWARM:    pv_swarm(&p);     break;
    case MCH_PL_MODAL:    pv_modal(&p);     break;
    case MCH_PL_ADDITIVE: pv_additive(&p);  break;
    case MCH_PL_CHORD:    pv_chord(&p);     break;
    case MCH_PL_NOISE:    pv_noise(&p);     break;
    case MCH_PL_PARTICLE: pv_particle(&p);  break;
    case MCH_PL_BD:       pv_bass_dr(&p);   break;
    case MCH_PL_SD:       pv_snare(&p);     break;
    case MCH_PL_HH:       pv_hihat(&p);     break;
    case MCH_PL_SPEECH:   pv_speech(&p);    break;
    case MCH_PL_VAVCF:    pv_va_vcf(&p);    break;
    case MCH_PL_PHDIST:   pv_ph_dist(&p);   break;
    case MCH_PL_TERRAIN:  pv_terrain(&p);   break;
    case MCH_PL_STRMCH:   pv_str_mch(&p);   break;
    case MCH_PL_CHIPTUNE: pv_chiptune(&p);  break;
    case MCH_PL_SIXOP1:   pv_six_op_1(&p);  break;
    case MCH_PL_SIXOP2:   pv_six_op_2(&p);  break;
    case MCH_PL_SIXOP3:   pv_six_op_3(&p);  break;
    default: break;
    }
}

/* RIFTIA: Dark 3D sculptural Melted-Wax Burl hydrothermal tube colony.
 * - True log-frequency X spacing from voice_riftia_spectrum() (1:1 with DSP).
 * - Pitch-black 3D occlusion with chiaroscuro rim lighting (ivory/amber lit left, dim shadow right),
 *   seamless drooping amorphous burls (zero pasted circles), and high negative-space contrast so active
 *   tubes stand out individually rather than forming a solid wall.
 * - Roots pinned rigidly to the seabed while stalks bend fluidly in deep-sea current, escalating into
 *   chaotic multi-frequency opposing eddies as K4 DETUNE increases. */
static PV_NOINLINE float pv_riftia_lobe(float f, float c, float w, float skew)
{
    float d = f - c;
    float sw = d < 0.0f ? w * (1.0f + skew) : w * (1.0f - skew * 0.55f);
    float z = d / (sw > 0.03f ? sw : 0.03f);
    float z2 = z * z;
    return 1.0f / (1.0f + z2 * (1.0f + 0.85f * z2));
}

static PV_NOINLINE float rv_clampf(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

static PV_NOINLINE float pv_sin01(float x)
{
    return pv_sin(pv_frac(x) * 6.2831853f);
}

static PV_NOINLINE void pv_riftia(float k1, float k2, float k3, float k4, float bumps, float twist, float t, float hit)
{
    static const int8_t DET_DIR[16] = {
        0, -85, 92, -64, 100, -95, 72, -58, 88, -100, 68, -82, 96, -74, 84, -90
    };
    float ratios[16], amps[16], xs[16], sk[16];
    uint8_t ord[16];
    int i, j;
    const int32_t base_y = 143;

    voice_riftia_spectrum(k1, k2, k3, k4, bumps, ratios, amps);

    /* Subtle dark seabed vent contour + sediment dashes */
    {
        int32_t px = 0, py = 143;
        for (i = 0; i <= 240; i += 8) {
            int32_t sy = 142 + pv_irnd(pv_sin((float)i * 0.011f) * 2.2f + pv_cos((float)i * 0.025f) * 1.1f);
            if (i > 0) pv_line(px, py, i, sy, PV_L);
            px = i; py = sy;
        }
        for (i = 10; i < 230; i += 20)
            pv_line(i, 148, i + 7, 148, PV_FILL);
    }

    for (i = 0; i < 16; i++) {
        float lr = fm_log2f(ratios[i] > 0.8f ? ratios[i] : 0.8f) * (1.0f / 4.05f);
        xs[i] = 12.0f + rv_clampf(lr, 0.0f, 1.0f) * 216.0f;
        sk[i] = amps[i] + (float)((i * 7) & 15) * 0.008f;
        ord[i] = (uint8_t)i;
    }
    /* Back-to-front painter's sort: dormant buds & dimmer tubes first, tallest foreground tubes occlude cleanly */
    for (i = 1; i < 16; i++) {
        uint8_t key = ord[i];
        float kv = sk[key];
        j = i - 1;
        while (j >= 0 && sk[ord[j]] > kv) {
            ord[j + 1] = ord[j];
            j--;
        }
        ord[j + 1] = key;
    }

    for (i = 0; i < 16; i++) {
        int idx = ord[i];
        float a = amps[idx];
        /* High visual contrast: quiet partials stay small dormant buds so active tubes stand out individually */
        float vis_a = a * a * (0.45f + 0.55f * a);
        float h = 6.0f + vis_a * 108.0f + hit * a * 4.5f;
        int32_t top_y = base_y - pv_irnd(h);
        int32_t y, step_y;
        float x0 = xs[idx];
        float det_s = (float)DET_DIR[idx] * 0.01f;
        float h1 = pv_hash(idx * 17 + 3);
        float h2 = pv_hash(idx * 31 + 7);
        float h3 = pv_hash(idx * 47 + 11);
        float lobe1_f = 0.25f + h1 * 0.34f;
        float lobe2_f = 0.56f + h2 * 0.26f;
        float side1 = (h3 > 0.5f) ? 1.0f : -1.0f;
        float crook_s = ((idx & 1) ? -1.0f : 1.0f) * (0.6f + h1 * 0.7f);
        float h_sc = rv_clampf(h * (1.0f / 75.0f), 0.12f, 1.35f);
        /* Fluid underwater current + chaotic multi-frequency opposing eddies scaling aggressively with K4 DETUNE! */
        float calm_sway = pv_sin01(t * 0.16f + x0 * 0.0045f) * (7.5f + 5.0f * vis_a) * h_sc;
        float chaos_w1  = pv_sin01(t * (0.29f + (float)idx * 0.071f) + h1);
        float chaos_w2  = pv_sin01(t * (0.53f + (float)idx * 0.113f) + h2);
        float chaos_mid = pv_sin01(t * (0.41f + (float)idx * 0.089f) + h3);
        float det_lean  = det_s * k4 * (12.0f + 9.0f * vis_a) * h_sc;
        float det_chaos = k4 * (0.35f + 0.65f * k4) * (chaos_w1 * 12.0f + chaos_w2 * 7.5f) * h_sc;
        float total_tip = calm_sway + det_lean + det_chaos;
        float mid_whip  = (chaos_mid * k4 * 8.5f + crook_s * (2.2f + k4 * 2.0f)) * h_sc;
        /* Prominent TWIST morph: 0% sleek calm vent -> 100% gnarled helical torsion, swollen burls & glowing bioluminescent edges */
        float deform    = 0.45f + 1.55f * twist;
        float tw_amp    = twist * (0.35f + 0.65f * twist) * (2.6f + 5.8f * vis_a) * h_sc;
        float tw_freq   = 3.4f + 5.8f * twist;
        float tw_ph     = h2 * 6.2831853f + t * (0.45f + 1.15f * twist);

        uint16_t c_lit, c_shd, c_crs, c_rim;
        int32_t prev_xl = 0, prev_xr = 0, prev_y = base_y;
        int32_t fold1_y = base_y - pv_irnd(h * lobe1_f);
        int32_t fold2_y = base_y - pv_irnd(h * lobe2_f);
        int32_t f1_xl = 0, f1_xr = 0, f2_xl = 0, f2_xr = 0;

        if (top_y < 21) top_y = 21; /* clear top-right RIFTIA title bar */
        if (a < 0.24f) {
            c_lit = PV_D; c_shd = PV_L; c_crs = PV_FILL; c_rim = PV_D;
        } else if (a > 0.64f) {
            c_lit = twist > 0.78f ? PV_G : PV_W_C;
            c_shd = twist > 0.55f ? PV_YD : PV_GR;
            c_crs = twist > 0.58f ? PV_G : (twist > 0.28f ? PV_Y : PV_L);
            c_rim = twist > 0.50f ? PV_G : (twist > 0.22f ? PV_Y : PV_W_C);
        } else {
            c_lit = twist > 0.72f ? PV_W_C : PV_Y;
            c_shd = PV_YD;
            c_crs = twist > 0.58f ? PV_Y : PV_YF;
            c_rim = twist > 0.58f ? PV_G : PV_Y;
        }

        step_y = (h > 36.0f) ? 2 : 1;
        for (y = base_y; y >= top_y; y -= step_y) {
            float f = (float)(base_y - y) / (float)(base_y - top_y > 0 ? base_y - top_y : 1);
            if (f > 1.0f) f = 1.0f;
            /* Root is strictly fixed at f = 0 (dx == 0)! Cantilever f^2 bend + mid-shaft crook + helical TWIST wring */
            float tw_a = f * tw_freq + tw_ph;
            float tw_s = pv_sin(tw_a);
            float cx = x0 + total_tip * f * f + mid_whip * f * (1.0f - f) * 2.2f + tw_amp * f * tw_s;
            /* Slimmer individual stalk + root flare + TWIST-scaled drooping melted-wax burls + helical pinch */
            float rflare = (f < 0.18f) ? (1.0f - f * (1.0f / 0.18f)) * (1.3f + vis_a * 1.3f) : 0.0f;
            float bw = pv_lerp(2.2f + vis_a * 1.5f, 1.5f + vis_a * 1.1f, f) + rflare;
            float tw_pinch = 1.0f + twist * 0.34f * pv_cos(tw_a);
            /* Melted-wax drooping blisters (skew > 0 -> steeper upper shoulder, sagging drooping belly!) */
            float b1 = pv_riftia_lobe(f, lobe1_f, 0.11f, 0.62f) * (2.5f + vis_a * 3.8f) * deform;
            float b2 = pv_riftia_lobe(f, lobe2_f, 0.095f, 0.45f) * (1.8f + vis_a * 2.7f) * deform;
            float wL = bw * tw_pinch + (side1 > 0.0f ? b1 : b2 * 0.85f);
            float wR = bw * (2.0f - tw_pinch) + (side1 < 0.0f ? b1 : b2 * 0.85f);
            int32_t xl = pv_irnd(cx - wL);
            int32_t xr = pv_irnd(cx + wR);
            if (xr <= xl) xr = xl + 1;

            /* Pitch-black solid 3D occlusion band (masks all rear tubes cleanly) */
            pv_rect(xl, y - step_y + 1, xr - xl + 1, step_y, PV_BG);

            if (y < base_y) {
                uint16_t e_lit = (twist > 0.42f && f > 0.55f && a > 0.45f) ? c_rim : c_lit;
                pv_line(prev_xr, prev_y, xr, y, c_shd);
                pv_line(prev_xl, prev_y, xl, y, e_lit);
                /* Helical internal torsion rib visible at higher TWIST */
                if (twist > 0.36f && vis_a > 0.28f && (xr - xl) >= 5) {
                    int32_t rx = xl + pv_irnd((float)(xr - xl) * (0.5f + 0.34f * tw_s));
                    pv_pset(rx, y, c_crs);
                }
            }
            if (y <= fold1_y && prev_y >= fold1_y) { f1_xl = xl; f1_xr = xr; }
            if (y <= fold2_y && prev_y >= fold2_y) { f2_xl = xl; f2_xr = xr; }
            prev_xl = xl; prev_xr = xr; prev_y = y;
            if (y == top_y) break;
            if (y - step_y < top_y) step_y = y - top_y;
        }

        /* Delicate open crescent skin-fold crease inside the biggest drooping burls (no closed circles!) */
        if (vis_a > 0.22f && f1_xr > f1_xl + 4) {
            int32_t w = f1_xr - f1_xl, d = (side1 > 0.0f) ? 1 : -1;
            int32_t fx = (d > 0) ? (f1_xl + (w * 38) / 100) : (f1_xr - (w * 38) / 100);
            pv_line(fx, fold1_y - 3, fx + d, fold1_y + 1, c_crs);
            pv_line(fx + d, fold1_y + 1, fx - d, fold1_y + 4, c_crs);
        }
        if (vis_a > 0.48f && f2_xr > f2_xl + 4) {
            int32_t w = f2_xr - f2_xl;
            int32_t fx = side1 > 0.0f ? (f2_xr - (w * 36) / 100) : (f2_xl + (w * 36) / 100);
            pv_line(fx, fold2_y - 2, fx, fold2_y + 3, c_crs);
        }

        /* Dark-filled lopsided rimmed crater mouth at apex */
        {
            int32_t mx = (prev_xl + prev_xr) / 2;
            int32_t mr = (prev_xr - prev_xl) / 2, sy;
            if (mr < 2) mr = 2;
            pv_rect(mx - mr + 1, top_y - 1, mr * 2 - 1, 3, PV_BG);
            for (sy = -2; sy <= 2; sy += 4) {
                uint16_t mc = (sy < 0) ? c_rim : c_shd;
                pv_line(mx - mr, top_y, mx - mr + 2, top_y + sy, mc);
                pv_line(mx - mr + 2, top_y + sy, mx + mr - 2, top_y + sy, mc);
                pv_line(mx + mr - 2, top_y + sy, mx + mr, top_y, mc);
            }
            /* Flowing hydrothermal bubble-mote swarm rising & dispersing in the current above active craters */
            if (vis_a > 0.24f) {
                int n_motes = 3 + (int)(vis_a * 4.5f) + (int)(twist * 2.5f);
                float plume_h = 26.0f + vis_a * 28.0f + twist * 14.0f;
                int k;
                for (k = 0; k < n_motes; k++) {
                    float hk = pv_hash(idx * 43 + k * 19 + 5);
                    float spd = 0.26f + 0.24f * hk + 0.18f * twist;
                    float age = pv_frac(t * spd + h1 + (float)k * 0.173f + hk * 0.41f);
                    int32_t dy = 3 + pv_irnd(age * plume_h);
                    int32_t py = top_y - dy;
                    if (py >= 16 && py < base_y) {
                        /* Motes fan out in a rising plume cone and drift with the ocean current + swirling eddies */
                        float spread_x = (hk - 0.5f) * (3.0f + age * (14.0f + 10.0f * twist));
                        float eddy = pv_sin01(t * (0.45f + 0.4f * hk) + h2 + (float)k * 0.31f)
                                     * (2.2f + age * (4.5f + 4.0f * k4));
                        int32_t px = mx + pv_irnd(spread_x + eddy + calm_sway * age * 0.55f);
                        uint16_t sp_c = (age < 0.30f) ? c_rim
                                      : ((age < 0.68f) ? (twist > 0.48f ? PV_G : PV_Y) : (twist > 0.65f ? PV_YD : PV_D));
                        pv_pset(px, py, sp_c);
                        if (age < 0.24f && (k & 1) == 0 && vis_a > 0.48f)
                            pv_pset(px + 1, py, c_lit); /* crisp 2px bubble glint near the vent mouth */
                    }
                }
            }
        }
    }
}

static void draw_riftia_viz(float eff_bumps, float eff_twist)
{
    float k[4];
    (void)pv_begin_frame(k, 1, 0);
    pv_riftia(k[0], k[1], k[2], k[3], eff_bumps, eff_twist, pv_anim_t, pv_hit_env);
}

/* =================================================== 26. RAINS (5-BODY MORPH) === */
/* Unified continuous KA BODY morph visualizer (0.0=ICE, 0.25=METAL, 0.50=CRYSTAL, 0.75=GLASS, 1.0=WOOD):
 *   0.0 -> 1.0 ICE -> METAL    : 9 floating ice plates lift off the thawing lake, tilt & extrude bismuth steps.
 *   1.0 -> 2.0 METAL -> CRYSTAL: Those 9 bismuth plates expand, unwind & assemble into the concave geode hull,
 *                                shift texture from stepped metal to obsidian facets, & grow 5 diverse crystals.
 *   2.0 -> 3.0 CRYSTAL -> GLASS: The concave geode hull flattens into the dark obsidian table while the 5
 *                                crystals morph vertex-by-vertex into 5 eclectic glass curiosities.
 *   3.0 -> 4.0 GLASS -> WOOD   : All 5 glass vessels morph into woodland mushroom clusters while a gnarled
 *                                dark tree trunk & overarching bough bloom with tiered tree-growing shelf clusters!
 *   KS ATTACK inverted (0% = crisp hail, 100% = long velvety swell / drifting snow).
 *   Low-FLOW 1:1 sync: spawns single visual drops matching audible hits when playing! */
enum { RV_DROPS = 20, RV_HOTS = 12, RV_RIPS = 5, RV_NPLATES = 9 };
typedef struct {
    float x, y, vx, vy, tx, ty, tonal, rel;
    uint8_t active, bounces, shape;
    int8_t plate_idx;
} rv_drop_t;
typedef struct {
    float x, y, glow, tonal, rel;
} rv_hot_t;
typedef struct {
    float x, y, r, life, tonal;
} rv_rip_t;
typedef struct {
    rv_drop_t drops[RV_DROPS];
    rv_hot_t hots[RV_HOTS];
    rv_rip_t rips[RV_RIPS];
    float obj_glow[10], obj_tonal[10], obj_rel[10];
    uint8_t hot_rr, rip_rr;
    uint32_t rng, last_seq[N_TRACKS];
} rv_state_t;
static rv_state_t fl_rv_state;
#define rv fl_rv_state

typedef struct {
    uint8_t ice_x, ice_y, met_x, met_y, geo_x, geo_y;
    int8_t tilt_q; /* radians * 64 */
    uint8_t nv;
    int8_t px[6], py[6];
} rv_plate_t;

/* 9 irregular plates: ICE lake coords -> METAL floating coords -> CRYSTAL assembled geode-hull coords! */
static const rv_plate_t RV_PLATES[RV_NPLATES] = {
    {  46,  96,  44,  50,  46,  86,  18, 5, { -18,  -4, 17, 13, -12,  0 }, { -5,  -9, -4,  6,  7, 0 } },
    {  48, 114,  64,  94,  58, 112, -22, 5, { -20,   4, 22, 12, -15,  0 }, { -3,  -6, -1,  5,  5, 0 } },
    {  74, 127,  98, 120,  92, 124,  10, 4, { -15,  12, 17,-10,   0,  0 }, { -6,  -7,  4,  6,  0, 0 } },
    {  92,  87,  96,  40,  86,  64, -14, 4, { -11,   0, 12,  1,   0,  0 }, { -2,  -8, -1,  7,  0, 0 } },
    { 116, 107, 124,  74, 120,  94,  12, 6, { -22,  -6, 19, 23,   5,-17 }, { -4, -10, -6,  3,  9, 6 } },
    { 146,  88, 158,  44, 154,  64, -17, 6, { -15,   2, 16, 13,  -3,-14 }, { -4,  -8, -3,  5,  7, 3 } },
    { 192,  97, 198,  58, 192,  86,  20, 4, { -13,  11, 14, -8,   0,  0 }, { -5,  -6,  3,  6,  0, 0 } },
    { 190, 116, 182, 100, 182, 112, -15, 6, { -19,  -2, 18, 15,  -6,-16 }, { -3,  -8, -4,  6,  7, 4 } },
    { 154, 129, 148, 124, 148, 124,   9, 4, { -14,   8, 15, -9,   0,  0 }, { -5,  -6,  4,  6,  0, 0 } }
};

/* Tree-growing bracket/oyster mushroom clusters clinging to the gnarled tree trunk, overarching bough & right snag */
static const uint8_t RV_TREE_SHELVES[13][5] = {
    /* x, y, rx, ry, grp (0=trunk, 1=bough, 4=right snag) */
    {  20,  64, 13, 4, 0 }, {  36,  74, 19, 6, 0 }, {  18,  84, 15, 5, 0 },
    {  39,  94, 21, 6, 0 }, {  22, 105, 13, 4, 0 }, {  34, 116, 18, 6, 0 },
    {  53,  53, 15, 5, 1 }, {  73,  45, 18, 5, 1 }, {  93,  43, 13, 4, 1 }, { 111, 50, 12, 4, 1 },
    { 211,  80, 14, 5, 4 }, { 223,  94, 19, 6, 4 }, { 208, 107, 13, 4, 4 }
};

static PV_NOINLINE float rv_rand01(void)
{
    uint32_t x = rv.rng ? rv.rng : 0x5241494Eu;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rv.rng = x;
    return (float)(x & 0xFFFFu) * (1.0f / 65536.0f);
}

static PV_NOINLINE uint16_t rv_tone_col(float tonal, float bright)
{
    if (bright < 0.28f) return (tonal > 0.62f) ? PV_GF : ((tonal > 0.34f) ? PV_YF : PV_L);
    if (bright < 0.58f) return (tonal > 0.62f) ? PV_GD : ((tonal > 0.34f) ? PV_YD : PV_D);
    if (tonal < 0.34f)  return PV_W_C;
    if (tonal < 0.66f)  return PV_Y;
    return PV_G;
}

static PV_NOINLINE void rv_obj_wires(int idx, uint16_t rest_ec, uint16_t rest_sec, uint16_t *ec, uint16_t *sec)
{
    float e = rv.obj_glow[idx], ton = rv.obj_tonal[idx];
    if (e > 0.06f) {
        *ec = rv_tone_col(ton, 0.35f + e * 0.65f);
        *sec = rv_tone_col(ton, 0.14f + e * 0.34f);
    } else {
        *ec = rest_ec;
        *sec = rest_sec;
    }
}

static PV_NOINLINE void rv_morph_poly(const int8_t *a, const int8_t *b, int n,
                                      float ox, float oy, float sx, float sy, float m,
                                      uint16_t ec)
{
    int16_t px[10], py[10];
    int i;
    for (i = 0; i < n; i++) {
        float lx = b ? pv_lerp((float)a[i],     (float)b[i],     m) : (float)a[i];
        float ly = b ? pv_lerp((float)a[i + n], (float)b[i + n], m) : (float)a[i + n];
        px[i] = (int16_t)pv_irnd(ox + lx * sx);
        py[i] = (int16_t)pv_irnd(oy + ly * sy);
    }
    pv_fill_poly(px, py, n, PV_BG, ec);
}

static PV_NOINLINE void rv_draw_plate_poly(const rv_plate_t *pl, float cx, float cy,
                                           float sc, float rot, uint16_t stroke)
{
    float cs = pv_cos(rot), sn = pv_sin(rot);
    int16_t ox[6], oy[6];
    int i, n = (int)pl->nv;
    for (i = 0; i < n; i++) {
        float px = (float)pl->px[i] * sc, py = (float)pl->py[i] * sc;
        ox[i] = (int16_t)pv_irnd(cx + px * cs - py * sn);
        oy[i] = (int16_t)pv_irnd(cy + px * sn + py * cs);
    }
    pv_fill_poly(ox, oy, n, PV_BG, stroke);
}

/* Small crisp drop & snowflake micro-shapes (2-4 px): uniform at SCATR=0%, varied shapes as SCATR rises! */
static PV_NOINLINE void rv_draw_drop_shape(int32_t gx, int32_t gy, uint8_t shape, int is_snow, uint16_t col)
{
    if (is_snow) {
        switch (shape) {
        case 1: /* compact 3x3 + frost star */
            pv_line(gx, gy - 1, gx, gy + 1, col);
            pv_line(gx - 1, gy, gx + 1, gy, col);
            break;
        case 2: /* compact 3x3 x ice crystal */
            pv_pset(gx, gy, col);
            pv_pset(gx - 1, gy - 1, col); pv_pset(gx + 1, gy - 1, col);
            pv_pset(gx - 1, gy + 1, col); pv_pset(gx + 1, gy + 1, col);
            break;
        case 3: /* tiny 3x3 hollow diamond flake */
            pv_pset(gx, gy - 1, col); pv_pset(gx, gy + 1, col);
            pv_pset(gx - 1, gy, col); pv_pset(gx + 1, gy, col);
            break;
        case 4: /* delicate 4px vertical ice needle */
            pv_line(gx, gy - 2, gx, gy + 1, col);
            pv_pset(gx - 1, gy, col); pv_pset(gx + 1, gy, col);
            break;
        case 5: /* tiny 3x3 asymmetric frost mote */
            pv_pset(gx, gy - 1, col); pv_pset(gx, gy, col);
            pv_pset(gx + 1, gy, col); pv_pset(gx - 1, gy + 1, col);
            break;
        default: /* classic 5x5 snowflake (SCATR=0% uniform baseline) */
            pv_line(gx, gy - 2, gx, gy + 2, col);
            pv_line(gx - 2, gy, gx + 2, gy, col);
            pv_pset(gx - 1, gy - 1, col); pv_pset(gx + 1, gy - 1, col);
            pv_pset(gx - 1, gy + 1, col); pv_pset(gx + 1, gy + 1, col);
            break;
        }
        return;
    }
    switch (shape) {
    case 1: /* tiny 3px vertical raindrop teardrop */
        pv_line(gx, gy - 1, gx, gy + 1, col);
        pv_pset(gx - 1, gy, col);
        break;
    case 2: /* tiny 3x3 hollow diamond */
        pv_pset(gx, gy - 1, col); pv_pset(gx, gy + 1, col);
        pv_pset(gx - 1, gy, col); pv_pset(gx + 1, gy, col);
        break;
    case 3: /* tiny 3px angled crystal shard */
        pv_pset(gx - 1, gy - 1, col); pv_pset(gx, gy, col);
        pv_pset(gx + 1, gy + 1, col); pv_pset(gx, gy - 1, col);
        break;
    case 4: /* tiny 3x3 crisp + micro-spark */
        pv_line(gx, gy - 1, gx, gy + 1, col);
        pv_line(gx - 1, gy, gx + 1, gy, col);
        break;
    case 5: /* tiny 3x2 pebble / grain splinter */
        pv_pset(gx - 1, gy, col); pv_pset(gx, gy - 1, col);
        pv_pset(gx, gy, col);     pv_pset(gx + 1, gy, col);
        break;
    default: /* classic 2x2 droplet (SCATR=0% uniform baseline) */
        pv_rect(gx - 1, gy - 1, 2, 2, col);
        break;
    }
}

static PV_NOINLINE void rv_stem(float x0, float y0, float x1, float y1, float hw, uint16_t col)
{
    pv_linef(x0 - hw, y0, x1 - hw * 0.8f, y1, col);
    pv_linef(x0 + hw, y0, x1 + hw * 0.8f, y1, col);
}

static PV_NOINLINE void rv_plate_pt(const rv_plate_t *pl, int idx, float cx, float cy,
                                    float sc, float cs, float sn, float *ox, float *oy)
{
    float px = (float)pl->px[idx], py = (float)pl->py[idx];
    *ox = cx + (px * cs - py * sn) * sc;
    *oy = cy + (px * sn + py * cs) * sc;
}

static PV_NOINLINE void rv_lerp_u8_poly(const uint8_t *ux, const uint8_t *uy, int n,
                                        float ax, float ay, float g, uint16_t ec)
{
    int16_t px[8], py[8];
    int i;
    for (i = 0; i < n; i++) {
        px[i] = (int16_t)pv_irnd(pv_lerp(ax, (float)ux[i], g));
        py[i] = (int16_t)pv_irnd(pv_lerp(ay, (float)uy[i], g));
    }
    pv_fill_poly(px, py, n, PV_BG, ec);
}

static PV_NOINLINE float rv_wood_bob(int idx, float sm, float t, uint16_t rest_ec, uint16_t rest_sec,
                                     uint16_t *ec, uint16_t *sec)
{
    rv_obj_wires(idx, rest_ec, rest_sec, ec, sec);
    return sm * (pv_sin(t * 17.0f + (float)idx) * 2.8f + 2.1f) * rv.obj_glow[idx];
}

/* Shared Glass silhouettes ([x0..x_{n-1}, y0..y_{n-1}]) for seamless CRYSTAL -> GLASS -> WOOD morphing */
static const int8_t RV_G1[14] = {
    -4,-13,-12,  0, 12, 13,  4,
    -4,-16,-36,-36,-36,-16, -4
};
static const int8_t RV_G2[14] = {
   -15,-10, -5,  0,  5, 11, 16,
     0,-16,-33,-48,-31,-15,  1
};
static const int8_t RV_G3[20] = {
    -5, -5,-16,-16, -9,  9, 16, 16,  5,  5,
   -49,-35,-23, -7,  0,  0, -7,-23,-35,-49
};
static const int8_t RV_G4[12] = {
   -16,-10,  0, 10, 16,  0,
   -13, -3,  0, -3,-13,-13
};

/* 0.0 ICE <-> 1.0 METAL <-> 1.38 Converging Obsidian Slabs (pure-black wireframe + secondary relief wires!) */
static PV_NOINLINE void rv_draw_plates(float bf, float t, float dt)
{
    /* Wire palette: [0=ICE, 1=METAL, 2=OBSIDIAN] -> { primary_even, primary_odd, secondary_wire } */
    static const uint16_t PL_W[3][3] = {
        { RGB(144, 162, 172), RGB(172, 198, 206), RGB( 56,  72,  82) },
        { RGB(178, 126,  24), RGB(214, 154,  34), RGB( 96,  68,  16) },
        { RGB( 96, 102, 112), RGB(136, 142, 152), RGB( 48,  52,  60) }
    };
    float sm_im = pv_smoothstep(0.0f, 1.0f, bf);            /* 0 = ICE, 1 = METAL */
    float sm_mc = pv_smoothstep(1.0f, 1.38f, bf);           /* 0 = METAL, 1 = converged cracked slabs */
    int i, k;

    /* 1. Thawing alpine lake basin, far winter bank & open-water ripples (on ICE) */
    if (sm_im < 0.72f) {
        uint16_t c_bank = (sm_im < 0.35f) ? RGB(64, 80, 90) : PV_FILL;
        pv_quad(0.0f, 84.0f, 62.0f, 70.0f, 120.0f, 76.0f, c_bank);
        pv_quad(120.0f, 76.0f, 182.0f, 69.0f, 240.0f, 82.0f, c_bank);
        if (sm_im < 0.45f) {
            for (i = 0; i < 5; i++)
                pv_line(86 + (i & 1) * 7, 96 + i * 6, 152 - (i & 2) * 5, 96 + i * 6, RGB(28, 42, 50));
        }
        for (i = 0; i < RV_RIPS; i++) {
            rv_rip_t *rp = &rv.rips[i];
            if (rp->life <= 0.0f) continue;
            rp->r += 22.0f * dt;
            rp->life -= 1.25f * dt;
            if (rp->life > 0.05f && sm_im < 0.55f) {
                pv_ello(rp->x, rp->y, rp->r, rp->r * 0.34f, rv_tone_col(rp->tonal, 0.25f + rp->life * 0.75f));
                if (rp->r > 6.5f)
                    pv_ello(rp->x, rp->y, rp->r * 0.52f, rp->r * 0.17f, rp->tonal > 0.5f ? PV_GF : PV_L);
            }
        }
    }

    /* 2. Draw the 9 circular plates: pure-black occlusion fill + crisp primary & softer secondary relief wires */
    for (k = 0; k < RV_NPLATES; k++) {
        const rv_plate_t *pl = &RV_PLATES[k];
        float e = rv.obj_glow[k], ton = rv.obj_tonal[k];
        float met_w = sm_im * (1.0f - sm_mc);
        float wob = pv_sin(t * 32.0f + (float)k * 2.1f) * e * (0.24f * met_w);
        float bob = pv_sin(t * 20.0f + (float)k) * e * (1.8f * met_w);
        float cx = (bf <= 1.0f) ? pv_lerp((float)pl->ice_x, (float)pl->met_x, sm_im)
                                : pv_lerp((float)pl->met_x, (float)pl->geo_x, sm_mc);
        float cy = ((bf <= 1.0f) ? pv_lerp((float)pl->ice_y, (float)pl->met_y, sm_im)
                                 : pv_lerp((float)pl->met_y, (float)pl->geo_y, sm_mc)) + bob;
        float sc = 1.0f + 0.86f * sm_mc;
        float rot = ((float)pl->tilt_q * (1.0f / 64.0f)) * met_w + wob;
        int pm = (met_w > 0.44f) ? 1 : (sm_mc > 0.22f ? 2 : 0);
        uint16_t edge = (e > 0.06f) ? rv_tone_col(ton, 0.34f + e * 0.66f) : PL_W[pm][k & 1];
        uint16_t sec  = (e > 0.06f) ? rv_tone_col(ton, 0.16f + e * 0.32f) : PL_W[pm][2];

        /* Thickness underside bevel wire (gives crisp 3D slab relief without colored fills!) */
        if (met_w > 0.18f)
            rv_draw_plate_poly(pl, cx, cy + 2.6f * met_w, sc, rot, RGB(64, 46, 12));
        else if (sm_mc < 0.20f)
            rv_draw_plate_poly(pl, cx, cy + 2.0f * (1.0f - sm_im), sc, rot, RGB(40, 54, 62));

        rv_draw_plate_poly(pl, cx, cy, sc, rot, edge);

        if (met_w > 0.36f) {
            rv_draw_plate_poly(pl, cx, cy + 1.1f * met_w, sc * 0.66f, rot, sec);
            rv_draw_plate_poly(pl, cx, cy + 1.9f * met_w, sc * 0.34f, rot, e > 0.10f ? PV_W_C : RGB(72, 52, 12));
        } else {
            float cs = pv_cos(rot), sn = pv_sin(rot), x0, y0, x1, y1, x2, y2;
            rv_plate_pt(pl, 0, cx, cy, sc, cs, sn, &x0, &y0);
            rv_plate_pt(pl, (int)pl->nv / 2, cx, cy, sc, cs, sn, &x1, &y1);
            pv_linef(x0, y0, x1, y1, e > 0.12f ? PV_W_C : sec);
            if (sm_mc > 0.25f) {
                rv_plate_pt(pl, 1, cx, cy, sc, cs, sn, &x2, &y2);
                pv_linef(x2, y2, x1, y1, sm_mc > 0.62f ? PV_L : PV_FILL);
            }
            if (sm_mc > 0.58f && pl->nv >= 5) {
                rv_plate_pt(pl, (int)pl->nv - 1, cx, cy, sc, cs, sn, &x2, &y2);
                pv_linef(x2, y2, x1, y1, PV_FILL);
            }
        }
    }

    /* 3. Curved foreground rocky shoreline + frosted reeds (pure-black wireframe + secondary reed/pebble relief) */
    if (sm_im < 0.68f) {
        static const int8_t SH[16] = {
            0, 21, 46, 73, 99, 120, 120, 0,
            0, 15, 21, 20, 13,  -2,  35, 35
        };
        static const uint8_t RD[4][4] = {
            { 16, 126, 11, 107 }, { 22, 129, 20, 114 }, { 222, 124, 226, 106 }, { 215, 128, 217, 115 }
        };
        float dy = sm_im * 28.0f;
        uint16_t sc = (sm_im < 0.35f) ? PV_D : PV_L;
        rv_morph_poly(SH, 0, 8, 0.0f, 120.0f + dy, 2.0f, 1.0f, 0.0f, sc);
        pv_felle(26.0f, 137.0f + dy, 8.0f, 3.5f, PV_BG, PV_L);
        pv_felle(194.0f, 140.0f + dy, 9.0f, 3.8f, PV_BG, PV_L);
        for (i = 0; i < 4; i++)
            pv_linef((float)RD[i][0], (float)RD[i][1] + dy,
                     (float)RD[i][2], (float)RD[i][3] + dy, (i & 1) ? PV_L : sc);
    }
}

/* Concave Obsidian Geode Crater vertex with continuous flattening (flat=0 -> concave geode, flat=1 -> round table!) */
static PV_NOINLINE float rv_geode_jh(int c, int r, int k)
{
    return pv_hash(c * 127 + r * 311 + k * 74) - 0.5f;
}

static PV_NOINLINE void rv_geode_vert(int c, int r, float z_sc, float flat, float *ox, float *oy)
{
    float u = (float)c * (2.0f / 10.0f) - 1.0f;
    float v = (float)r * (2.0f / 6.0f) - 1.0f;
    float rad = pv_sqrt(u * u + v * v);
    float rc = rad < 1.12f ? rad : 1.12f;
    float j = 1.0f - flat;
    float lip = (v > 0.25f) ? (1.0f - (v - 0.25f) * 0.55f) : 1.0f;
    float z = (rc * rc * 30.0f * lip + rv_geode_jh(c, r, 1) * 9.0f) * z_sc * j;
    *ox = 120.0f + (u + rv_geode_jh(c, r, 2) * 0.11f * j) * 104.0f;
    *oy = pv_lerp(94.0f, 124.0f, flat) + (v + rv_geode_jh(c, r, 3) * 0.10f * j) * pv_lerp(48.0f, 23.0f, flat) - z * 0.54f;
}

/* Pure-black wireframe obsidian facet with subtle secondary edge relief & hit-edge ignition */
static PV_NOINLINE void rv_draw_facet(float x0, float y0, float x1, float y1, float x2, float y2,
                                      float lit, float flat)
{
    float cx = (x0 + x1 + x2) * (1.0f / 3.0f), cy = (y0 + y1 + y2) * (1.0f / 3.0f);
    float gmax = 0.0f, gton = 0.5f;
    int i;
    int16_t px[3], py[3];
    uint16_t edge;

    for (i = 0; i < RV_HOTS; i++) {
        if (rv.hots[i].glow > 0.04f) {
            float dx = cx - rv.hots[i].x, dy = cy - rv.hots[i].y;
            float rad = 16.0f + rv.hots[i].tonal * 18.0f;
            float d2 = dx * dx + dy * dy;
            if (d2 < rad * rad) {
                float g = (1.0f - pv_sqrt(d2) / rad) * rv.hots[i].glow * (0.60f + 0.40f * rv.hots[i].tonal);
                if (g > gmax) { gmax = g; gton = rv.hots[i].tonal; }
            }
        }
    }
    px[0] = (int16_t)pv_irnd(x0); py[0] = (int16_t)pv_irnd(y0);
    px[1] = (int16_t)pv_irnd(x1); py[1] = (int16_t)pv_irnd(y1);
    px[2] = (int16_t)pv_irnd(x2); py[2] = (int16_t)pv_irnd(y2);
    edge = (gmax > 0.08f && flat < 0.72f) ? rv_tone_col(gton, 0.32f + gmax * 0.68f)
         : ((flat > 0.55f) ? PV_FILL : ((lit > 0.68f) ? PV_D : ((lit > 0.36f) ? PV_L : PV_FILL)));
    pv_fill_poly(px, py, 3, PV_BG, edge);
}

/* 3D terminated hexagonal quartz crystal prism rooted at (bx, by) aiming toward floating sphere center (120, 26) */
static PV_NOINLINE void rv_quartz_prism(float bx, float by, float len, float hw, float ang_bias,
                                        uint16_t ec, uint16_t sec, float skew)
{
    float dx = 120.0f - bx, dy = 26.0f - by;
    float inv = 1.0f / (pv_sqrt(dx * dx + dy * dy) + 1e-4f);
    float ax = dx * inv, ay = dy * inv;
    if (ang_bias != 0.0f) {
        float ca = pv_cos(ang_bias), sa = pv_sin(ang_bias);
        float nax = ax * ca - ay * sa;
        ay = ax * sa + ay * ca;
        ax = nax;
    }
    {
        float px = -ay, py = ax;
        float sl = len * 0.68f, sw = hw * 0.94f;
        float bLx = bx - px * hw, bLy = by - py * hw;
        float bMx = bx + px * (hw * 0.16f) - ax * (hw * 0.25f);
        float bMy = by + py * (hw * 0.16f) - ay * (hw * 0.25f);
        float bRx = bx + px * hw, bRy = by + py * hw;
        float sLx = bx + ax * sl - px * sw, sLy = by + ay * sl - py * sw;
        float sMx = bx + ax * (sl - hw * 0.16f) + px * (sw * (0.16f + skew));
        float sMy = by + ay * (sl - hw * 0.16f) + py * (sw * (0.16f + skew));
        float sRx = bx + ax * sl + px * sw, sRy = by + ay * sl + py * sw;
        float apx = bx + ax * len + px * (hw * skew * 0.5f);
        float apy = by + ay * len + py * (hw * skew * 0.5f);
        int16_t vx[6], vy[6];

        vx[0] = (int16_t)pv_irnd(bLx); vy[0] = (int16_t)pv_irnd(bLy);
        vx[1] = (int16_t)pv_irnd(sLx); vy[1] = (int16_t)pv_irnd(sLy);
        vx[2] = (int16_t)pv_irnd(apx); vy[2] = (int16_t)pv_irnd(apy);
        vx[3] = (int16_t)pv_irnd(sRx); vy[3] = (int16_t)pv_irnd(sRy);
        vx[4] = (int16_t)pv_irnd(bRx); vy[4] = (int16_t)pv_irnd(bRy);
        vx[5] = (int16_t)pv_irnd(bMx); vy[5] = (int16_t)pv_irnd(bMy);
        pv_fill_poly(vx, vy, 6, PV_BG, ec);
        /* Clean 2-segment central facet ridge in softer relief shade */
        pv_linef(bMx, bMy, sMx, sMy, sec);
        pv_linef(sMx, sMy, apx, apy, sec);
    }
}

/* Smooth vertex morph from a 3D spherical-inward quartz crystal (m=0) into a GLASS curiosity (m=1) */
static PV_NOINLINE void rv_cry_to_glass_poly(float bx, float by, float len, float hw, float skew,
                                             const int8_t *gp, int n, float gx, float gy,
                                             float m, float grow, uint16_t ec, uint16_t sec)
{
    /* Parametric (t_along, t_perp) coordinates on the canted prism matched 1:1 with glass vertices! */
    float dx = 120.0f - bx, dy = 26.0f - by;
    float inv = 1.0f / (pv_sqrt(dx * dx + dy * dy) + 1e-4f);
    float ax = dx * inv, ay = dy * inv;
    float px = -ay, py = ax;
    float sl = len * 0.66f, sw = hw * 0.94f;
    float cx[10], cy[10];
    int16_t vx[10], vy[10];
    int i;

    if (n == 7) {
        /* 7-pt winding: bL -> midL -> sL -> apex -> sR -> midR -> bR (matches RV_G1 wineglass & RV_G2 prism!) */
        static const float TA[7] = { 0.00f, 0.34f, 0.66f, 1.00f, 0.66f, 0.34f, 0.00f };
        static const float TP[7] = {-1.00f,-0.98f,-0.94f, 0.00f, 0.94f, 0.98f, 1.00f };
        for (i = 0; i < 7; i++) {
            float along = len * TA[i] * grow;
            float perp = hw * (TP[i] + (i == 3 ? skew * 0.5f : 0.0f)) * grow;
            cx[i] = bx + ax * along + px * perp;
            cy[i] = by + ay * along + py * perp;
        }
    } else if (n == 10) {
        /* 10-pt winding: apex -> upL -> sL -> midL -> bL -> bR -> midR -> sR -> upR -> apex (matches RV_G3 decanter!) */
        static const float TA[10] = { 1.00f, 0.83f, 0.66f, 0.34f, 0.00f, 0.00f, 0.34f, 0.66f, 0.83f, 1.00f };
        static const float TP[10] = { 0.00f,-0.48f,-0.94f,-0.98f,-1.00f, 1.00f, 0.98f, 0.94f, 0.48f, 0.00f };
        for (i = 0; i < 10; i++) {
            float along = len * TA[i] * grow;
            float perp = hw * TP[i] * grow;
            cx[i] = bx + ax * along + px * perp;
            cy[i] = by + ay * along + py * perp;
        }
    } else if (n == 8) {
        /* 8-pt winding: bL -> midL -> sL -> apex -> sR -> midR -> bR -> bM (matches Fishbowl orb!) */
        static const float TA[8] = { 0.00f, 0.34f, 0.66f, 1.00f, 0.66f, 0.34f, 0.00f,-0.14f };
        static const float TP[8] = {-1.00f,-0.98f,-0.94f, 0.00f, 0.94f, 0.98f, 1.00f, 0.16f };
        for (i = 0; i < 8; i++) {
            float along = len * TA[i] * grow;
            float perp = hw * TP[i] * grow;
            cx[i] = bx + ax * along + px * perp;
            cy[i] = by + ay * along + py * perp;
        }
    } else {
        /* 6-pt winding: sL -> bL -> bM -> bR -> sR -> apex (matches RV_G4 coupe!) */
        static const float TA[6] = { 0.66f, 0.00f,-0.14f, 0.00f, 0.66f, 1.00f };
        static const float TP[6] = {-0.94f,-1.00f, 0.16f, 1.00f, 0.94f, 0.00f };
        for (i = 0; i < 6; i++) {
            float along = len * TA[i] * grow;
            float perp = hw * TP[i] * grow;
            cx[i] = bx + ax * along + px * perp;
            cy[i] = by + ay * along + py * perp;
        }
    }

    for (i = 0; i < n; i++) {
        float tx = gx + (float)gp[i] * grow;
        float ty = gy + (float)gp[i + n] * grow;
        vx[i] = (int16_t)pv_irnd(pv_lerp(cx[i], tx, m));
        vy[i] = (int16_t)pv_irnd(pv_lerp(cy[i], ty, m));
    }
    pv_fill_poly(vx, vy, n, PV_BG, ec);

    /* Clean 2-segment interior quartz ridge while in CRYSTAL stage */
    if (m < 0.42f) {
        float k = (1.0f - m * (1.0f / 0.42f)) * grow;
        float bMx = bx + px * (hw * 0.16f * k) - ax * (hw * 0.25f * k);
        float bMy = by + py * (hw * 0.16f * k) - ay * (hw * 0.25f * k);
        float sMx = bx + ax * ((sl - hw * 0.16f) * k) + px * (sw * (0.16f + skew) * k);
        float sMy = by + ay * ((sl - hw * 0.16f) * k) + py * (sw * (0.16f + skew) * k);
        float apx = bx + ax * (len * k) + px * (hw * skew * 0.5f * k);
        float apy = by + ay * (len * k) + py * (hw * skew * 0.5f * k);
        pv_linef(bMx, bMy, sMx, sMy, sec);
        pv_linef(sMx, sMy, apx, apy, sec);
    }
}

/* 3D Circular Ring: Spherical-center Geode Crystals (m=0) -> 3D Perspective Table Glass Ring (m=1)!
 * Drawn strictly BACK-TO-FRONT so foreground objects cleanly occlude background ones with PV_BG fill! */
static PV_NOINLINE void rv_draw_cry_glass(float m_cg, float grow, float t)
{
    static const int8_t G0_ORB[16] = {
       -18,-13, -6,  0,  6, 13, 18,  0,
         0,-13,-17,-18,-17,-13,  0, 18
    };
    float aux_sc = (m_cg < 0.50f) ? (1.0f - m_cg * 2.0f) * grow : 0.0f;
    uint16_t base_ec = (m_cg < 0.45f) ? PV_W_C : PV_GR;
    uint16_t base_sc = (m_cg < 0.45f) ? PV_D   : PV_L;
    uint16_t ec, sec, rim;
    float sx, by, ny;

    /* 0a. Back-center small interstitial quartz twin (retracts smoothly into obsidian as geode flattens) */
    if (aux_sc > 0.06f) {
        rv_obj_wires(2, PV_GR, PV_L, &ec, &sec);
        rv_quartz_prism(127.0f, 76.0f, 11.0f * aux_sc, 2.8f * aux_sc,  0.14f, sec, PV_FILL, 0.10f);
        rv_quartz_prism(120.0f, 74.0f, 18.0f * aux_sc, 4.0f * aux_sc,  0.00f, ec,  sec,    -0.08f);
    }

    /* 1. Site 1 — BACK-LEFT (x=82): Tall Quartz Twin (82, 79) -> Tall Wineglass (82, 112) */
    rv_obj_wires(1, base_ec, base_sc, &ec, &sec);
    rim = (rv.obj_glow[1] > 0.06f) ? PV_W_C : PV_GR;
    sx = 82.0f + pv_sin(t * 40.0f + 1.0f) * rv.obj_glow[1] * (1.5f * m_cg);
    by = 112.0f; ny = by - 36.0f * grow;
    if (aux_sc > 0.06f)
        rv_quartz_prism(73.0f, 82.0f, 18.0f * aux_sc, 3.6f * aux_sc, -0.18f, sec, PV_FILL, 0.12f);
    if (m_cg > 0.25f) {
        float gs = (m_cg - 0.25f) * (1.0f / 0.75f);
        pv_felle(82.0f, by, 10.0f * gs, 2.6f * gs, PV_BG, sec);
        rv_stem(82.0f, by, sx, ny, 1.0f, sec);
    }
    rv_cry_to_glass_poly(82.0f, 79.0f, 32.0f, 5.2f, -0.10f, RV_G1, 7, sx, ny, m_cg, grow, ec, sec);
    if (m_cg > 0.45f) {
        float gs = (m_cg - 0.45f) * (1.0f / 0.55f);
        pv_ello(sx, ny - 36.0f * grow, 12.0f * gs, 3.6f * gs, rim);
        pv_ello(sx, ny - 18.0f * grow, 11.0f * gs, 2.4f * gs, sec);
    }

    /* 2. Site 3 — BACK-RIGHT (x=158): Stout Cathedral Quartz (158, 79) -> Bulbous Apothecary Decanter (158, 112) */
    rv_obj_wires(3, base_ec, base_sc, &ec, &sec);
    rim = (rv.obj_glow[3] > 0.06f) ? PV_W_C : PV_GR;
    sx = 158.0f + pv_sin(t * 40.0f + 3.0f) * rv.obj_glow[3] * (1.5f * m_cg);
    if (aux_sc > 0.06f)
        rv_quartz_prism(168.0f, 82.0f, 15.0f * aux_sc, 3.4f * aux_sc,  0.18f, sec, PV_FILL, 0.12f);
    rv_cry_to_glass_poly(158.0f, 79.0f, 28.0f, 6.2f,  0.10f, RV_G3, 10, sx, 112.0f, m_cg, grow, ec, sec);
    if (m_cg > 0.45f) {
        float gs = (m_cg - 0.45f) * (1.0f / 0.55f);
        pv_ello(sx, 112.0f - 49.0f * grow, 6.0f * gs, 2.0f * gs, rim);
        pv_ello(sx, 112.0f - 15.0f * grow, 13.5f * gs, 3.2f * gs, sec);
        pv_linef(sx - 9.0f * gs, 112.0f - 23.0f * grow, sx - 9.0f * gs, 112.0f - 8.0f * grow, PV_FILL);
    }

    /* 3. Site 0 — MID-LEFT (x=48): Splayed Quartz Twin (52, 96) -> Round Fishbowl Orb (48, 126) */
    rv_obj_wires(0, base_ec, base_sc, &ec, &sec);
    rim = (rv.obj_glow[0] > 0.06f) ? PV_W_C : PV_GR;
    sx = 48.0f + pv_sin(t * 40.0f) * rv.obj_glow[0] * (1.5f * m_cg);
    if (aux_sc > 0.06f)
        rv_quartz_prism(57.0f, 103.0f, 17.0f * aux_sc, 3.6f * aux_sc,  0.22f, sec, PV_FILL, 0.12f);
    if (m_cg < 0.78f)
        rv_cry_to_glass_poly(52.0f, 96.0f, 29.0f, 5.4f, -0.10f, G0_ORB, 8, sx, 108.0f, m_cg, grow, ec, sec);
    else
        pv_felle(sx, 108.0f, 18.0f, 18.0f, PV_BG, ec);
    if (m_cg > 0.38f) {
        float gs = (m_cg - 0.38f) * (1.0f / 0.62f);
        pv_felle(sx, 108.0f - 15.0f * gs, 10.0f * gs, 2.8f * gs, PV_BG, rim);
        pv_ello(sx, 108.0f + 2.0f, 16.0f * gs, 3.8f * gs, sec);
    }

    /* 4. Site 4 — MID-RIGHT (x=192): Leaning Quartz Sceptre (188, 96) -> Wide Shallow Coupe (192, 126) */
    rv_obj_wires(4, base_ec, base_sc, &ec, &sec);
    rim = (rv.obj_glow[4] > 0.06f) ? PV_W_C : PV_GR;
    sx = 192.0f + pv_sin(t * 40.0f + 4.0f) * rv.obj_glow[4] * (1.5f * m_cg);
    by = 126.0f; ny = by - 31.0f * grow;
    if (aux_sc > 0.06f)
        rv_quartz_prism(182.0f, 103.0f, 14.0f * aux_sc, 3.2f * aux_sc, -0.20f, sec, PV_FILL, 0.12f);
    if (m_cg > 0.25f) {
        float gs = (m_cg - 0.25f) * (1.0f / 0.75f);
        pv_felle(192.0f, by, 9.5f * gs, 2.5f * gs, PV_BG, sec);
        rv_stem(192.0f, by, sx, ny, 1.0f, sec);
    }
    rv_cry_to_glass_poly(188.0f, 96.0f, 27.0f, 5.0f,  0.10f, RV_G4, 6, sx, ny, m_cg, grow, ec, sec);
    if (m_cg > 0.42f) {
        float gs = (m_cg - 0.42f) * (1.0f / 0.58f);
        pv_ello(sx, ny - 13.0f * grow, 16.0f * gs, 3.8f * gs, rim);
        pv_ello(sx, ny - 6.0f * grow, 12.0f * gs, 2.2f * gs, sec);
    }

    /* 4b. Front-left & front-right small interstitial quartz stubs (retract smoothly as geode flattens) */
    if (aux_sc > 0.06f) {
        rv_obj_wires(0, PV_GR, PV_L, &ec, &sec);
        rv_quartz_prism( 76.0f, 112.0f, 12.0f * aux_sc, 2.8f * aux_sc, -0.16f, sec, PV_FILL, 0.10f);
        rv_quartz_prism( 84.0f, 114.0f, 19.0f * aux_sc, 4.0f * aux_sc,  0.00f, ec,  sec,    -0.08f);
        rv_obj_wires(4, PV_GR, PV_L, &ec, &sec);
        rv_quartz_prism(164.0f, 112.0f, 11.0f * aux_sc, 2.8f * aux_sc,  0.16f, sec, PV_FILL, 0.10f);
        rv_quartz_prism(156.0f, 114.0f, 20.0f * aux_sc, 4.2f * aux_sc,  0.00f, ec,  sec,     0.08f);
    }

    /* 5. Site 2 — FRONT-CENTER (x=122): Bold Foreground Quartz (122, 120) -> Triangular Optical Prism (122, 141) */
    rv_obj_wires(2, base_ec, base_sc, &ec, &sec);
    sx = 122.0f + pv_sin(t * 40.0f + 2.0f) * rv.obj_glow[2] * (1.5f * m_cg);
    if (aux_sc > 0.06f)
        rv_quartz_prism(112.0f, 118.0f, 16.0f * aux_sc, 3.6f * aux_sc, -0.18f, sec, PV_FILL, 0.12f);
    rv_cry_to_glass_poly(122.0f, 120.0f, 31.0f, 6.4f, -0.06f, RV_G2, 7, sx, 141.0f, m_cg, grow, ec, sec);
    if (m_cg > 0.42f) {
        /* Crisp optical prism front refraction edge & inner shadow rib */
        float gs = (m_cg - 0.42f) * (1.0f / 0.58f);
        pv_linef(sx, 141.0f - 48.0f * grow, sx + 5.0f * gs, 141.0f + 1.0f, ec);
        pv_linef(sx, 141.0f - 48.0f * grow, sx - 4.0f * gs, 141.0f, sec);
    }
}

/* Map vertex i of a 4/5/6-vertex RV_PLATES polygon onto its target 2x2 geode hull quad (TL, TR, BR, BL). */
static PV_NOINLINE void rv_plate_tgt_pt(int nv, int i,
                                        float ax, float ay, float bx, float by,
                                        float ex, float ey, float dx, float dy,
                                        float *ox, float *oy)
{
    if (nv == 4) {
        if (i == 0)      { *ox = ax; *oy = ay; }
        else if (i == 1) { *ox = bx; *oy = by; }
        else if (i == 2) { *ox = ex; *oy = ey; }
        else             { *ox = dx; *oy = dy; }
    } else if (nv == 5) {
        if (i == 0)      { *ox = ax; *oy = ay; }
        else if (i == 1) { *ox = 0.5f * (ax + bx); *oy = 0.5f * (ay + by); }
        else if (i == 2) { *ox = bx; *oy = by; }
        else if (i == 3) { *ox = ex; *oy = ey; }
        else             { *ox = dx; *oy = dy; }
    } else {
        if (i == 0)      { *ox = ax; *oy = ay; }
        else if (i == 1) { *ox = 0.5f * (ax + bx); *oy = 0.5f * (ay + by); }
        else if (i == 2) { *ox = bx; *oy = by; }
        else if (i == 3) { *ox = ex; *oy = ey; }
        else if (i == 4) { *ox = 0.5f * (ex + dx); *oy = 0.5f * (ey + dy); }
        else             { *ox = dx; *oy = dy; }
    }
}

/* Option B (1.0 METAL -> 1.56 Welded Geode Hull): 9 metal plates morph vertex-by-vertex onto their
 * spatially matched 2x2 geode hull panels (with 2 bridge panels unfolding at top/bottom center) and
 * flash warm amber along the newly welded seams as they fuse into obsidian. */
static PV_NOINLINE void rv_draw_metal_weld(float bf, float t)
{
    static const uint8_t P2G[RV_NPLATES][2] = {
        {0, 2}, {2, 2}, {2, 4}, {2, 0}, {4, 2}, {6, 0}, {8, 2}, {6, 2}, {6, 4}
    };
    static const uint8_t BRG[2][3] = { {4, 0, 1}, {4, 4, 0} }; /* c, r, is_top */
    float m = pv_smoothstep(1.0f, 1.56f, bf);
    float z_sc = 0.15f + 0.41f * m;
    float met_w = 1.0f - pv_smoothstep(0.68f, 1.0f, m);
    float seam = pv_sin(rv_clampf((m - 0.72f) * (1.0f / 0.28f), 0.0f, 1.0f) * FM_PI);
    float br_m = pv_smoothstep(0.35f, 1.0f, m);
    int k, i;

    /* 1. Top-center (4,0) and bottom-center (4,4) bridge panels unfold cleanly from the converging seam */
    if (br_m > 0.02f) {
        for (k = 0; k < 2; k++) {
            int c = BRG[k][0], r = BRG[k][1], is_top = BRG[k][2];
            float ax, ay, bx, by, dx, dy, ex, ey, mx, my;
            int16_t px[4], py[4];
            uint16_t col = (seam > 0.35f) ? PV_Y : ((seam > 0.10f || m < 0.75f) ? PV_YD : PV_L);
            rv_geode_vert(c,     r,     z_sc, 0.0f, &ax, &ay);
            rv_geode_vert(c + 2, r,     z_sc, 0.0f, &bx, &by);
            rv_geode_vert(c,     r + 2, z_sc, 0.0f, &dx, &dy);
            rv_geode_vert(c + 2, r + 2, z_sc, 0.0f, &ex, &ey);
            mx = 0.25f * (ax + bx + dx + ex);
            my = is_top ? 0.5f * (dy + ey) : 0.5f * (ay + by);
            px[0] = (int16_t)pv_irnd(pv_lerp(mx, ax, br_m)); py[0] = (int16_t)pv_irnd(pv_lerp(my, ay, br_m));
            px[1] = (int16_t)pv_irnd(pv_lerp(mx, bx, br_m)); py[1] = (int16_t)pv_irnd(pv_lerp(my, by, br_m));
            px[2] = (int16_t)pv_irnd(pv_lerp(mx, ex, br_m)); py[2] = (int16_t)pv_irnd(pv_lerp(my, ey, br_m));
            px[3] = (int16_t)pv_irnd(pv_lerp(mx, dx, br_m)); py[3] = (int16_t)pv_irnd(pv_lerp(my, dy, br_m));
            pv_fill_poly(px, py, 4, PV_BG, col);
            if (br_m > 0.45f) pv_line(px[0], py[0], px[2], py[2], PV_FILL);
        }
    }

    /* 2. All 9 metal plates morph vertex-by-vertex onto their target 2x2 geode hull quad */
    for (k = 0; k < RV_NPLATES; k++) {
        const rv_plate_t *pl = &RV_PLATES[k];
        int c = P2G[k][0], r = P2G[k][1], nv = (int)pl->nv;
        float e = rv.obj_glow[k], ton = rv.obj_tonal[k];
        float wob = pv_sin(t * 32.0f + (float)k * 2.1f) * e * (0.24f * met_w);
        float bob = pv_sin(t * 20.0f + (float)k) * e * (1.8f * met_w);
        float rot = ((float)pl->tilt_q * (1.0f / 64.0f)) * (1.0f - m) + wob;
        float cs = pv_cos(rot), sn = pv_sin(rot);
        float ax, ay, bx, by, dx, dy, ex, ey, qcx, qcy;
        float mx[6], my[6];
        int16_t vx[6], vy[6];
        uint16_t edge, sec;

        rv_geode_vert(c,     r,     z_sc, 0.0f, &ax, &ay);
        rv_geode_vert(c + 2, r,     z_sc, 0.0f, &bx, &by);
        rv_geode_vert(c,     r + 2, z_sc, 0.0f, &dx, &dy);
        rv_geode_vert(c + 2, r + 2, z_sc, 0.0f, &ex, &ey);
        qcx = 0.25f * (ax + bx + dx + ex);
        qcy = 0.25f * (ay + by + dy + ey);

        for (i = 0; i < nv; i++) {
            float sx, sy, tx, ty;
            rv_plate_pt(pl, i, (float)pl->met_x, (float)pl->met_y + bob, 1.0f, cs, sn, &sx, &sy);
            rv_plate_tgt_pt(nv, i, ax, ay, bx, by, ex, ey, dx, dy, &tx, &ty);
            mx[i] = pv_lerp(sx, tx, m);
            my[i] = pv_lerp(sy, ty, m);
            vx[i] = (int16_t)pv_irnd(mx[i]);
            vy[i] = (int16_t)pv_irnd(my[i]);
        }

        if (met_w > 0.14f) {
            int16_t bvy[6];
            int16_t bdy = (int16_t)pv_irnd(2.6f * met_w);
            for (i = 0; i < nv; i++) bvy[i] = (int16_t)(vy[i] + bdy);
            pv_fill_poly(vx, bvy, nv, PV_BG, RGB(64, 46, 12));
        }

        if (e > 0.06f) {
            edge = rv_tone_col(ton, 0.34f + e * 0.66f);
            sec  = rv_tone_col(ton, 0.16f + e * 0.32f);
        } else if (seam > 0.42f) {
            edge = PV_Y;
            sec  = PV_YD;
        } else if (seam > 0.14f) {
            edge = PV_YD;
            sec  = PV_L;
        } else if (met_w > 0.45f) {
            edge = (k & 1) ? RGB(214, 154, 34) : RGB(178, 126, 24);
            sec  = RGB(96, 68, 16);
        } else {
            edge = (r < 3) ? PV_D : PV_L;
            sec  = PV_FILL;
        }

        pv_fill_poly(vx, vy, nv, PV_BG, edge);

        if (met_w > 0.28f) {
            int16_t ix[6], iy[6];
            for (i = 0; i < nv; i++) {
                float sx, sy, tx, ty;
                rv_plate_pt(pl, i, (float)pl->met_x, (float)pl->met_y + bob + 1.1f * met_w, 0.66f, cs, sn, &sx, &sy);
                rv_plate_tgt_pt(nv, i, ax, ay, bx, by, ex, ey, dx, dy, &tx, &ty);
                ix[i] = (int16_t)pv_irnd(pv_lerp(sx, pv_lerp(qcx, tx, 0.66f), m));
                iy[i] = (int16_t)pv_irnd(pv_lerp(sy, pv_lerp(qcy, ty, 0.66f), m));
            }
            pv_fill_poly(ix, iy, nv, PV_BG, sec);
        }
        if (m > 0.35f) {
            int d_idx = (nv == 4) ? 2 : 3;
            pv_linef(mx[0], my[0], mx[d_idx], my[d_idx], m > 0.72f ? PV_L : PV_FILL);
        }
    }
}

/* 1.56 Welded Hull -> 1.84 Subdividing Geode -> 2.0 CRYSTAL -> 3.0 GLASS */
static PV_NOINLINE void rv_draw_geode_stage(float z_sc, float flat, float m_cg, float grow,
                                            float detail, float sep, float t)
{
    int r, c;
    float vx[11 * 7], vy[11 * 7];
    (void)sep;
    if (flat < 0.92f) {
        for (r = 0; r <= 6; r++)
            for (c = 0; c <= 10; c++)
                rv_geode_vert(c, r, z_sc, flat, &vx[r * 11 + c], &vy[r * 11 + c]);

        /* Intermediary Stage 2 (detail 0->1): subdivision vertices smoothly split out from coarse edges into geode */
        if (detail < 0.99f) {
            for (r = 0; r <= 6; r += 2) {
                for (c = 1; c < 10; c += 2) {
                    int idx = r * 11 + c;
                    vx[idx] = pv_lerp(0.5f * (vx[idx - 1] + vx[idx + 1]), vx[idx], detail);
                    vy[idx] = pv_lerp(0.5f * (vy[idx - 1] + vy[idx + 1]), vy[idx], detail);
                }
            }
            for (r = 1; r < 6; r += 2) {
                for (c = 0; c <= 10; c += 2) {
                    int idx = r * 11 + c;
                    vx[idx] = pv_lerp(0.5f * (vx[idx - 11] + vx[idx + 11]), vx[idx], detail);
                    vy[idx] = pv_lerp(0.5f * (vy[idx - 11] + vy[idx + 11]), vy[idx], detail);
                }
                for (c = 1; c < 10; c += 2) {
                    int idx = r * 11 + c;
                    float mx = 0.25f * (vx[idx - 12] + vx[idx - 10] + vx[idx + 10] + vx[idx + 12]);
                    float my = 0.25f * (vy[idx - 12] + vy[idx - 10] + vy[idx + 10] + vy[idx + 12]);
                    vx[idx] = pv_lerp(mx, vx[idx], detail);
                    vy[idx] = pv_lerp(my, vy[idx], detail);
                }
            }
        }

        /* Draw rows 0..4, then all 3D spherical-inward crystals on top, then row 5 front obsidian lip! */
        for (r = 0; r < 6; r++) {
            if (r == 5 && grow > 0.04f && flat < 0.55f) rv_draw_cry_glass(m_cg, grow, t);
            for (c = 0; c < 10; c++) {
                float mu = ((float)c + 0.5f) * (2.0f / 10.0f) - 1.0f;
                float mv = ((float)r + 0.5f) * (2.0f / 6.0f) - 1.0f;
                if (mu * mu + mv * mv > 1.06f) continue;
                {
                    int a = r * 11 + c, b = a + 1, d = a + 11, e = d + 1;
                    float lit1 = (r < 3) ? (0.45f + (float)c * 0.04f) : (0.18f + (float)(10 - c) * 0.04f);
                    if (((c + r) & 1) == 0) {
                        rv_draw_facet(vx[a], vy[a], vx[b], vy[b], vx[e], vy[e], lit1, flat);
                        rv_draw_facet(vx[a], vy[a], vx[e], vy[e], vx[d], vy[d], lit1 * 0.72f, flat);
                    } else {
                        rv_draw_facet(vx[a], vy[a], vx[b], vy[b], vx[d], vy[d], lit1, flat);
                        rv_draw_facet(vx[b], vy[b], vx[e], vy[e], vx[d], vy[d], lit1 * 0.72f, flat);
                    }
                }
            }
        }
        /* Option B: fading warm seam afterglow on the 11 newly welded coarse seams as subdivision begins */
        if (detail < 0.35f && flat < 0.05f) {
            uint16_t gc = (detail < 0.16f) ? PV_Y : PV_YD;
            for (r = 0; r < 6; r += 2) {
                for (c = 0; c < 10; c += 2) {
                    float mu = ((float)c + 1.0f) * (2.0f / 10.0f) - 1.0f;
                    float mv = ((float)r + 1.0f) * (2.0f / 6.0f) - 1.0f;
                    if (mu * mu + mv * mv > 1.06f) continue;
                    {
                        int a = r * 11 + c, b = a + 2, d = a + 22, e = d + 2;
                        pv_linef(vx[a], vy[a], vx[b], vy[b], gc);
                        pv_linef(vx[b], vy[b], vx[e], vy[e], gc);
                        pv_linef(vx[e], vy[e], vx[d], vy[d], gc);
                        pv_linef(vx[d], vy[d], vx[a], vy[a], gc);
                    }
                }
            }
        }
        /* Once flattening past halfway into table, draw vessels cleanly ON TOP of the flattened front rim! */
        if (grow > 0.04f && flat >= 0.55f) rv_draw_cry_glass(m_cg, grow, t);
    } else {
        /* 3.0 GLASS: Pure-black round dark table with softer secondary inner perspective ring */
        pv_felle(120.0f, 124.0f, 102.0f, 23.0f, PV_BG, PV_L);
        pv_ello(120.0f, 124.0f, 78.0f, 15.0f, PV_FILL);
        rv_draw_cry_glass(1.0f, 1.0f, t);
    }
}

/* 4 distinct wild shelf/oyster/polypore organic irregular silhouettes + secondary concentric growth ring */
static PV_NOINLINE void rv_shelf(int sh, float ox, float oy, float sx, float sy, uint16_t ec, uint16_t sec)
{
    static const int8_t SH[4][16] = {
        { -10, -7, -2,  3,  8, 10,  5, -5,   2, -7, -9, -6,-10, -1,  7,  5 }, /* 0: scalloped 3-lobed turkey-tail */
        { -10, -6,  0,  7, 10,  6, -1, -8,   3, -8,-10, -6,  4,  8,  5,  6 }, /* 1: drooping ruffled oyster-ear */
        { -10, -8, -2,  4, 10,  9,  2, -6,  -2, -9,-10, -7, -2,  6,  9,  6 }, /* 2: chunky knobby polypore */
        { -10, -6, -1,  5, 10,  7,  1, -7,   0, -9, -6,-10,  1,  7,  5,  6 }  /* 3: asymmetrical wavy cap */
    };
    rv_morph_poly(SH[sh], 0, 8, ox, oy, sx, sy, 0.0f, ec);
    if (fm_fabsf(sx) > 0.65f) {
        int i;
        float isx = sx * 0.56f, isy = sy * 0.56f;
        int32_t x0 = pv_irnd(ox + (float)SH[sh][7] * isx);
        int32_t y0 = pv_irnd(oy + (float)SH[sh][15] * isy);
        for (i = 0; i < 8; i++) {
            int32_t x1 = pv_irnd(ox + (float)SH[sh][i] * isx);
            int32_t y1 = pv_irnd(oy + (float)SH[sh][i + 8] * isy);
            pv_line(x0, y0, x1, y1, sec);
            x0 = x1; y0 = y1;
        }
    }
}

/* 3.0 GLASS -> 4.0 WOOD: 3D Fairy-Ring Circular Woodland Clearing + Bark-Grained Tree & Wild Shelf Clusters!
 * Pure-black wireframe + softer darker secondary relief wires, drawn strictly BACK-TO-FRONT! */
static PV_NOINLINE void rv_draw_glass_wood(float m, float t)
{
    static const uint8_t TRK_X[8] = {   4,  10,  14,  34, 114,  96,  38,  46 };
    static const uint8_t TRK_Y[8] = { 134,  82,  28,  34,  48,  55,  56, 134 };
    static const uint8_t SNG_X[5] = { 206, 212, 226, 232, 234 };
    static const uint8_t SNG_Y[5] = { 132,  84,  62,  68, 132 };
    static const int8_t W1[14] = { -10, -8, -5,  0,  5,  8, 10,    4, -4,-12,-20,-12, -4,  4 };
    static const int8_t W2[14] = { -28,-22, -7,  0,  7, 22, 28,    2, -9,-13,-17,-13, -9,  2 };
    static const int8_t W3[20] = { -18,-16,-11, -5,  0,  5, 11, 16, 18,  0,
                                     2, -7,-13,-16,-17,-16,-13, -7,  2,  4 };
    static const int8_t W4[12] = { -14, -8,  0,  8, 14,  0,      -10, -2,  4, -2,-10,-10 };
    static const int8_t TUFT[3][3] = { { -14, 44, 8 }, { 11, 41, 8 }, { 18, 28, 7 } };
    float sm = pv_smoothstep(0.0f, 1.0f, m), tg = pv_smoothstep(0.08f, 0.92f, m);
    int is_w = (sm > 0.45f);
    uint16_t rest_ec  = is_w ? PV_YD : PV_GR;
    uint16_t rest_sec = is_w ? RGB(92, 66, 16) : PV_L;
    uint16_t stem_c   = is_w ? RGB(96, 68, 18) : PV_L;
    uint16_t ec, sec;
    int i;
    float bob, bx, by, ny;

    /* 1. Round dark table warms into 3D circular mossy fairy-ring clearing */
    pv_felle(120.0f, 124.0f, 102.0f + 3.0f * sm, 23.0f + 1.0f * sm, PV_BG,
             is_w ? RGB(104, 74, 18) : PV_L);
    pv_ello(120.0f, 124.0f, 78.0f, 15.0f, is_w ? RGB(54, 38, 10) : PV_FILL);

    /* 2. Gnarled tree trunk, overarching bough, right snag (with vertical bark-grain wires) + 13 wild shelves */
    if (tg > 0.04f) {
        rv_lerp_u8_poly(TRK_X, TRK_Y, 8, 18.0f, 134.0f, tg, RGB(116, 82, 18));
        rv_lerp_u8_poly(SNG_X, SNG_Y, 5, 222.0f, 132.0f, tg, RGB(104, 74, 16));
        if (tg > 0.45f) {
            uint16_t bk = RGB(62, 44, 10);
            pv_linef(16.0f, 132.0f, 20.0f, 44.0f, bk);
            pv_linef(28.0f, 132.0f, 30.0f, 52.0f, bk);
            pv_linef(220.0f, 130.0f, 224.0f, 76.0f, bk);
        }
        for (i = 0; i < 13; i++) {
            int g = RV_TREE_SHELVES[i][4];
            float sh_g = pv_smoothstep(0.18f + (float)(i & 3) * 0.12f, 0.96f, m);
            if (sh_g <= 0.05f) continue;
            rv_obj_wires(g, (i & 1) ? PV_YD : RGB(154, 108, 22), RGB(76, 54, 12), &ec, &sec);
            bob = pv_sin(t * 18.0f + (float)i) * rv.obj_glow[g] * 1.8f;
            rv_shelf((i + (i >> 2)) & 3, (float)RV_TREE_SHELVES[i][0], (float)RV_TREE_SHELVES[i][1] + bob,
                     ((g == 4 || i == 7 || i == 9) ? -0.10f : 0.10f) * (float)RV_TREE_SHELVES[i][2] * sh_g,
                     0.13f * (float)RV_TREE_SHELVES[i][3] * sh_g, ec, sec);
        }
    }

    /* 3. Site 1 — BACK-LEFT (82, 112 -> 114): Tall Wineglass -> Caespitose Fanning Inkcap Tuft */
    bob = rv_wood_bob(1, sm, t, rest_ec, rest_sec, &ec, &sec);
    by = pv_lerp(112.0f, 114.0f, sm);
    ny = pv_lerp(76.0f, 68.0f, sm) + bob;
    if (sm > 0.30f) {
        float ts = (sm - 0.30f) * (1.0f / 0.70f);
        for (i = 0; i < 3; i++) {
            float tx1 = 82.0f + (float)TUFT[i][0] * ts;
            float ty1 = by - (float)TUFT[i][1] * ts + bob * 0.7f;
            pv_linef(82.0f, by, tx1, ty1 + 2.0f, sec);
            rv_morph_poly(W1, 0, 7, tx1, ty1, (float)TUFT[i][2] * 0.10f * ts, 0.85f * ts, 0.0f, ec);
            pv_linef(tx1, ty1 - 14.0f * ts, tx1, ty1 + 2.0f * ts, sec);
        }
    }
    rv_stem(82.0f, by, 82.0f, ny + 2.0f, 1.4f, stem_c);
    rv_morph_poly(RV_G1, W1, 7, 82.0f, ny, 1.0f, 1.0f, sm, ec);
    if (sm > 0.45f) pv_linef(82.0f, ny - 18.0f, 82.0f, ny + 3.0f, sec);
    else pv_ello(82.0f, ny - 36.0f, 12.0f * (1.0f - sm * 2.0f), 3.6f * (1.0f - sm * 2.0f), ec);

    /* 4. Site 3 — BACK-RIGHT (158, 112 -> 114): Bulbous Decanter -> Spotted Amanita Toadstool */
    bob = rv_wood_bob(3, sm, t, rest_ec, rest_sec, &ec, &sec);
    by = pv_lerp(112.0f, 114.0f, sm);
    ny = pv_lerp(112.0f, 76.0f, sm) + bob;
    if (sm > 0.25f) {
        rv_stem(158.0f, by, 158.0f, ny + 2.0f, 2.8f, stem_c);
        pv_felle(158.0f, ny + 2.5f, 16.5f * sm, 3.2f * sm, PV_BG, sec);
    }
    rv_morph_poly(RV_G3, W3, 10, 158.0f, ny, 1.0f, 1.0f, sm, ec);
    if (sm > 0.50f) {
        uint16_t spc = rv.obj_glow[3] > 0.12f ? PV_W_C : PV_GR;
        pv_rect(152, pv_irnd(ny - 8.0f), 2, 2, spc);
        pv_rect(162, pv_irnd(ny - 10.0f), 2, 2, spc);
    }

    /* 5. Site 0 — MID-LEFT (48, 126 -> 128): Fishbowl Orb -> Irregular Mossy Root Puffball Cluster */
    bob = rv_wood_bob(0, sm, t, is_w ? RGB(184, 148, 48) : PV_GR, is_w ? RGB(96, 76, 22) : PV_L, &ec, &sec);
    bx = pv_lerp(48.0f, 50.0f, sm);
    ny = pv_lerp(108.0f, 127.0f, sm) + bob;
    if (sm < 0.55f) {
        float gs = 1.0f - sm * (1.0f / 0.55f);
        pv_felle(bx, ny, pv_lerp(18.0f, 10.0f, sm), pv_lerp(18.0f, 7.5f, sm), PV_BG, ec);
        pv_felle(bx, ny - 15.0f * gs, 10.0f * gs, 2.8f * gs, PV_BG, ec);
        pv_ello(bx, ny + 2.0f, 15.0f * gs, 3.5f * gs, sec);
    } else {
        float bs = (sm - 0.55f) * (1.0f / 0.45f);
        rv_shelf(1, bx + 12.0f * bs, ny + 2.0f, 0.72f * bs, 0.65f * bs, ec, sec);
        rv_shelf(3, bx - 10.0f * bs, ny + 1.0f, 0.68f * bs, 0.62f * bs, ec, sec);
        rv_shelf(2, bx, ny, 1.05f, 0.82f, ec, sec);
    }

    /* 6. Site 4 — MID-RIGHT (192, 126): Coupe Glass -> Upturned Chanterelle Clump */
    bob = rv_wood_bob(4, sm, t, rest_ec, rest_sec, &ec, &sec);
    ny = pv_lerp(95.0f, 102.0f, sm) + bob;
    rv_stem(192.0f, 126.0f, 192.0f, ny + 2.0f, 1.8f, stem_c);
    rv_morph_poly(RV_G4, W4, 6, 192.0f, ny, 1.0f, 1.0f, sm, ec);
    pv_ello(192.0f, ny - pv_lerp(13.0f, 9.5f, sm), pv_lerp(16.0f, 12.0f, sm), pv_lerp(3.8f, 2.8f, sm), ec);
    if (sm > 0.45f) {
        pv_linef(184.0f, ny - 6.0f, 190.0f, ny + 3.0f, sec);
        pv_linef(200.0f, ny - 6.0f, 194.0f, ny + 3.0f, sec);
    }

    /* 7. Site 2 — FRONT-CENTER (122, 141): Triangular Optical Prism -> Broad Umbrella Parasol + Understory */
    bob = rv_wood_bob(2, sm, t, rest_ec, rest_sec, &ec, &sec);
    ny = pv_lerp(141.0f, 95.0f, sm) + bob;
    if (sm > 0.25f) {
        rv_stem(122.0f, 141.0f, 122.0f, ny + 2.0f, 3.0f * sm, stem_c);
        pv_felle(122.0f, ny + 3.0f, 26.0f * sm, 4.4f * sm, PV_BG, sec);
        if (sm > 0.50f) {
            /* Softer secondary radial gill ribs under the broad parasol cap */
            pv_linef(104.0f, ny + 2.0f, 118.0f, ny + 4.0f, sec);
            pv_linef(140.0f, ny + 2.0f, 126.0f, ny + 4.0f, sec);
        }
    }
    rv_morph_poly(RV_G2, W2, 7, 122.0f, ny, 1.0f, 1.0f, sm, ec);
    if (sm > 0.50f) {
        /* Subtle secondary cap ribs on parasol dome + 2 irregular baby understory caps framing front */
        float bs = (sm - 0.50f) * 2.0f;
        pv_linef(122.0f, ny - 16.0f, 108.0f, ny - 2.0f, sec);
        pv_linef(122.0f, ny - 16.0f, 136.0f, ny - 2.0f, sec);
        pv_linef(105.0f, 141.0f, 105.0f, 130.0f, sec);
        rv_shelf(3, 105.0f, 128.0f, 0.70f * bs, 0.56f * bs, ec, sec);
        pv_linef(138.0f, 140.0f, 138.0f, 128.0f, sec);
        rv_shelf(0, 138.0f, 126.0f, 0.78f * bs, 0.62f * bs, ec, sec);
    } else {
        float gs = 1.0f - sm * 2.0f;
        pv_linef(122.0f, ny - 48.0f, 122.0f + 5.0f * gs, ny + 1.0f, ec);
        pv_linef(122.0f, ny - 48.0f, 122.0f - 4.0f * gs, ny, sec);
    }
}

/* Clamp any point strictly inside the concave Obsidian Geode basin ellipse (cx=120, cy=98, rx=78, ry=26). */
static PV_NOINLINE void rv_clamp_in_geode(float *x, float *y)
{
    float dx = (*x - 120.0f) * (1.0f / 78.0f);
    float dy = (*y - 98.0f)  * (1.0f / 26.0f);
    float d2 = dx * dx + dy * dy;
    if (d2 > 0.76f) {
        float sc = pv_sqrt(0.76f / d2);
        *x = 120.0f + (*x - 120.0f) * sc;
        *y = 98.0f  + (*y - 98.0f)  * sc;
    }
}

static PV_NOINLINE void draw_rains_viz(float env, float body01)
{
    float k[4];
    float dt = pv_begin_frame(k, 1, 0), t = pv_anim_t;
    float pitch = k[1], scatr = k[2];
    voice_rains_ev_t evs[6];
    int n_ev;
    float bf = rv_clampf(body01, 0.0f, 1.0f) * 4.0f;
    int is_snow = (bf < 0.55f && env < 0.45f);
    int is_metal = (bf >= 0.55f && bf <= 1.45f);
    int in_geode = (bf > 1.38f && bf < 2.45f);
    int i, k_i, ev_i;
    n_ev = voice_poll_rains_events((int)last_trk, &rv.last_seq[last_trk], evs, 6);

    for (i = 0; i < RV_HOTS; i++) {
        if (rv.hots[i].glow > 0.0f)
            rv.hots[i].glow = rv_clampf(rv.hots[i].glow - pv_lerp(7.5f, 0.65f, rv.hots[i].rel) * dt, 0.0f, 1.0f);
    }
    for (i = 0; i < 10; i++) {
        if (rv.obj_glow[i] > 0.0f)
            rv.obj_glow[i] = rv_clampf(rv.obj_glow[i] - pv_lerp(6.8f, 0.70f, rv.obj_rel[i]) * dt, 0.0f, 1.0f);
    }

    /* Spawn drops strictly from real DSP events (no idle drops when nothing is playing!) */
    for (ev_i = 0; ev_i < n_ev; ev_i++) {
        int slot = -1;
        for (i = 0; i < RV_DROPS; i++) if (!rv.drops[i].active) { slot = i; break; }
        if (slot < 0) break;
        {
            rv_drop_t *d = &rv.drops[slot];
            float ti = evs[ev_i].tonal;
            float ri = evs[ev_i].rel;
            float u = rv_clampf(evs[ev_i].u, 0.04f, 0.96f);
            float lead_s = evs[ev_i].lead_s;
            float tx, ty;
            int8_t pk = -1;

            if (is_metal) {
                int pi = (int)(u * 8.99f);
                if (pi < 0) pi = 0; else if (pi >= RV_NPLATES) pi = RV_NPLATES - 1;
                pk = (int8_t)pi;
                tx = (float)RV_PLATES[pi].met_x;
                ty = (float)RV_PLATES[pi].met_y;
            } else if (in_geode) {
                tx = 48.0f + u * 144.0f;
                ty = 96.0f + (rv_rand01() - 0.5f) * (10.0f + 28.0f * pitch);
                rv_clamp_in_geode(&tx, &ty);
            } else {
                tx = 24.0f + u * 192.0f;
                ty = (bf > 3.2f && tx < 115.0f && rv_rand01() < 0.45f)
                   ? (48.0f + rv_rand01() * 58.0f)
                   : (106.0f + (rv_rand01() - 0.5f) * (12.0f + 34.0f * pitch));
            }

            d->tx = tx; d->ty = ty; d->plate_idx = pk;
            d->tonal = ti; d->rel = ri; d->bounces = 0; d->active = 1u;
            /* K3 SCATR controls drop shape variety (uniform at 0% -> 5 tiny varied micro-shapes at 100%) */
            d->shape = (rv_rand01() < scatr) ? (uint8_t)(1u + (rv.rng % 5u)) : 0u;
            if (lead_s <= 0.02f) {
                /* 0 ms key-down splash: arrive directly on surface for immediate impact flash + bounce! */
                d->x = tx; d->y = ty; d->vx = 0.0f; d->vy = 40.0f;
            } else {
                /* Lookahead flight: exact velocity so drop strikes (tx, ty) right as the DSP rings its note! */
                float flight = lead_s - 0.015f;
                if (flight < 0.06f) flight = 0.06f;
                d->y = 14.0f;
                d->x = tx + (rv_rand01() - 0.5f) * 8.0f;
                d->vx = (tx - d->x) / flight;
                d->vy = (ty - d->y) / flight;
            }
        }
    }

    /* Continuous 4-transition physical morphing body behind particles (with Wu AA strokes!) */
    pv_aa_on = 1u;
    if (bf <= 1.0f) {
        rv_draw_plates(bf, t, dt);
    } else if (bf < 1.56f) {
        rv_draw_metal_weld(bf, t);
    } else if (bf <= 2.16f) {
        float p_sub = pv_smoothstep(1.56f, 1.84f, bf);
        float p_grow = pv_smoothstep(1.62f, 1.86f, bf);
        rv_draw_geode_stage(0.56f + 0.44f * p_sub, 0.0f, 0.0f, p_grow, p_sub, 0.0f, t);
    } else if (bf <= 3.04f) {
        float m = pv_smoothstep(2.16f, 2.96f, bf);
        rv_draw_geode_stage(1.0f, m, m, 1.0f, 1.0f, 0.0f, t);
    } else {
        rv_draw_glass_wood(pv_smoothstep(3.04f, 4.0f, bf), t);
    }
    pv_aa_on = 0u;

    /* Update & draw falling/bouncing particles */
    for (i = 0; i < RV_DROPS; i++) {
        rv_drop_t *d = &rv.drops[i];
        if (!d->active) continue;
        d->x += (is_snow ? pv_sin(t * 2.2f + (float)i * 1.7f) * 14.0f : d->vx) * dt;
        d->y += d->vy * dt;
        if (!is_snow && d->bounces > 0u) d->vy += 230.0f * dt;

        if (is_metal) {
            if (d->bounces == 0u && d->plate_idx >= 0) {
                if (d->y >= d->ty) {
                    int pk = (int)d->plate_idx;
                    rv.obj_glow[pk] = 1.0f; rv.obj_tonal[pk] = d->tonal; rv.obj_rel[pk] = d->rel;
                    d->bounces = 1u;
                    d->x = d->tx;
                    d->y = d->ty - 5.5f;
                    d->vx = ((float)RV_PLATES[pk].tilt_q * (1.0f / 64.0f)) * 115.0f + (rv_rand01() - 0.5f) * 32.0f;
                    d->vy = -34.0f - rv_rand01() * 28.0f;
                }
            } else {
                for (k_i = 0; k_i < RV_NPLATES; k_i++) {
                    float px = (float)RV_PLATES[k_i].met_x, py = (float)RV_PLATES[k_i].met_y;
                    if (fm_fabsf(d->x - px) < 15.0f && fm_fabsf(d->y - py) < 6.0f && d->vy > 0.0f) {
                        rv.obj_glow[k_i] = 1.0f; rv.obj_tonal[k_i] = d->tonal; rv.obj_rel[k_i] = d->rel;
                        if (d->bounces < 2u) {
                            d->bounces++;
                            d->vx = ((float)RV_PLATES[k_i].tilt_q * (1.0f / 64.0f)) * 115.0f + (rv_rand01() - 0.5f) * 32.0f;
                            d->vy = -34.0f - rv_rand01() * 28.0f;
                            d->y = py - 5.5f;
                        } else d->active = 0u;
                        break;
                    }
                }
            }
            if (!d->active || d->y > 146.0f || d->x < 2.0f || d->x > 238.0f) { d->active = 0u; continue; }
        } else {
            if (in_geode && d->bounces > 0u) {
                if (d->x < 46.0f || d->x > 194.0f) { d->x = rv_clampf(d->x, 46.0f, 194.0f); d->vx = -d->vx * 0.6f; }
            }
            if (d->y >= d->ty) {
                if (bf < 0.55f && fm_fabsf(d->x - 120.0f) < 40.0f && d->ty > 94.0f && d->ty < 126.0f) {
                    rv_rip_t *rp = &rv.rips[rv.rip_rr];
                    rv.rip_rr = (uint8_t)((rv.rip_rr + 1u) % RV_RIPS);
                    rp->x = d->x; rp->y = d->ty; rp->r = 2.0f; rp->life = 0.95f; rp->tonal = d->tonal;
                    d->active = 0u;
                    continue;
                }
                if (in_geode) rv_clamp_in_geode(&d->x, &d->ty);
                {
                    rv_hot_t *h = &rv.hots[rv.hot_rr];
                    int oi = (bf < 0.55f) ? (int)((d->x - 20.0f) * (9.0f / 200.0f))
                                          : (int)((d->x - 24.0f) * (5.0f / 192.0f));
                    rv.hot_rr = (uint8_t)((rv.hot_rr + 1u) % RV_HOTS);
                    h->x = d->x; h->y = d->ty; h->glow = 1.0f; h->tonal = d->tonal; h->rel = d->rel;
                    if (oi < 0) oi = 0; else if (oi > 8) oi = 8;
                    rv.obj_glow[oi] = 1.0f; rv.obj_tonal[oi] = d->tonal; rv.obj_rel[oi] = d->rel;
                }
                if (!is_snow && d->bounces < (in_geode ? 2u : 1u) && (in_geode || env >= 0.45f)) {
                    float nx = d->x + (120.0f - d->x) * 0.25f + (rv_rand01() - 0.5f) * 30.0f;
                    float ny = d->ty + (98.0f - d->ty) * 0.22f + (rv_rand01() - 0.5f) * 14.0f;
                    float hop_t = 0.24f + rv_rand01() * 0.14f;
                    if (in_geode) rv_clamp_in_geode(&nx, &ny);
                    d->bounces++; d->y = d->ty - 1.5f; d->tx = nx; d->ty = ny;
                    d->vx = (nx - d->x) / hop_t;
                    d->vy = rv_clampf((ny - d->y - 115.0f * hop_t * hop_t) / hop_t, -56.0f, -24.0f);
                } else { d->active = 0u; continue; }
            }
        }
        {
            int32_t gx = pv_irnd(d->x), gy = pv_irnd(d->y);
            uint16_t gc = d->bounces > 0u ? PV_W_C : rv_tone_col(d->tonal, 0.95f);
            rv_draw_drop_shape(gx, gy, d->shape, is_snow, gc);
        }
    }
}

/* =================================================== DRYAD (V1C) === */
/* Coupled physical-modeling resonators (OSC_DRYAD & FX_DRYAD):
 * Approved V1C design: W1 (Athel Loren Sapling-Fury) & W2 (Branchwraith Aspect) facing each other at
 * +-66 deg intense near-profile 3/4 angles in locked eye contact, seen from an 18 deg high-angle camera.
 * Pure #000000 solid occlusion + multi-shade chiaroscuro relief wireframe ONLY (zero fills/textures,
 * zero hanging moss/strings, zero idle breathing jitter, zero extra global SRAM).
 *
 * Parameter mapping:
 * - KA MORPH (0..1): 5-world continuous morph (WOOD -> SKIN -> METAL -> REED -> TWIN-T) reshaping crowns,
 *   angular facets, relief-wire textures, metal cool-steel tint, and Twin-T halos.
 * - K1 COUPLE + K2 DRIVE: NEUTRAL -> FROWNING -> SHOUTING facial expressions + Star-Corona Scream Burst.
 * - K3 RATIO: Resonator B/C subtle elevation/rotation stance.
 * - KS CYCLE (OSC) / MIX+CYCLE (FX): 2D painter-split Circular Magic Wave amplitude, ring count & mint core.
 * - K4 FILTER: Circular Magic Wave harmonic lobe count (5..12 lobes) & standing-wave sharpness. */

typedef struct {
    float cx, cy;
    float xx, xy, yx, yy;
    float sc;
} dy2_xf_t;

typedef struct {
    float wood, skin, metal, reed, twint;
    uint16_t c_hi;    /* bright ivory / steel-white key rim & fangs */
    uint16_t c_rim;   /* primary lit silhouette (amber -> cool gold-steel in METAL) */
    uint16_t c_mid;   /* secondary sculptural relief wire (warm ochre) */
    uint16_t c_dim;   /* softer interior grain / shadow contour */
    uint16_t c_mint;  /* electric mint highlight (shouting eyes, throat, burst, inner magic wave) */
    uint16_t c_mdim;  /* softer mint dim accent */
} dy_mat_t;

static PV_NOINLINE void dy2_set(dy2_xf_t *xf, float cx, float cy, float sc, float deg, int flip_x)
{
    float rad = deg * (FM_PI * (1.0f / 180.0f));
    float c = pv_cos(rad) * sc, s = pv_sin(rad) * sc;
    float fx = flip_x ? -1.0f : 1.0f;
    xf->cx = cx; xf->cy = cy; xf->sc = sc;
    xf->xx =  c * fx; xf->xy = -s;
    xf->yx =  s * fx; xf->yy =  c;
}

static PV_NOINLINE void dy2_pt(const dy2_xf_t *xf, float lx, float ly, int16_t *ox, int16_t *oy)
{
    *ox = (int16_t)pv_irnd(xf->cx + lx * xf->xx + ly * xf->xy);
    *oy = (int16_t)pv_irnd(xf->cy + lx * xf->yx + ly * xf->yy);
}

static PV_NOINLINE void dy2_seg(const dy2_xf_t *xf, float x0, float y0, float x1, float y1, uint16_t col)
{
    int16_t ax, ay, bx, by;
    dy2_pt(xf, x0, y0, &ax, &ay);
    dy2_pt(xf, x1, y1, &bx, &by);
    pv_line(ax, ay, bx, by, col);
}

static PV_NOINLINE void dy2_poly_i8(const dy2_xf_t *xf, const int8_t pts[][2], int n, uint16_t edge)
{
    int16_t sx[12], sy[12];
    int i;
    if (n > 12) n = 12;
    for (i = 0; i < n; i++)
        dy2_pt(xf, (float)pts[i][0], (float)pts[i][1], &sx[i], &sy[i]);
    pv_fill_poly(sx, sy, n, PV_BG, edge);
}

static PV_NOINLINE void dy_morph_weights(float morph01, float wA[5], float wB[5])
{
    static const uint8_t pairA[15] = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 0, 0, 4, 4, 3, 3 };
    static const uint8_t pairB[15] = { 0, 1, 1, 2, 2, 3, 3, 4, 4, 4, 2, 2, 1, 1, 0 };
    float p = fm_clampf(morph01, 0.0f, 1.0f) * 14.0f;
    int idx = (int)p;
    float f;
    int i;
    if (idx < 0) idx = 0;
    if (idx > 13) idx = 13;
    f = p - (float)idx;
    for (i = 0; i < 5; i++) { wA[i] = 0.0f; wB[i] = 0.0f; }
    wA[pairA[idx]]     += 1.0f - f;
    wA[pairA[idx + 1]] += f;
    wB[pairB[idx]]     += 1.0f - f;
    wB[pairB[idx + 1]] += f;
}

static PV_NOINLINE void dy_init_mat_w(dy_mat_t *m, const float w[5])
{
    float cool;
    int r1, g1, b1, r2, g2, b2, r3, g3, b3;
    m->wood  = w[0];
    m->skin  = w[1];
    m->metal = w[2];
    m->reed  = w[3];
    m->twint = w[4];
    cool = m->metal * 0.78f + m->twint * 0.45f;

    r1 = 255; g1 = (int)(120.0f + cool * 98.0f); b1 = (int)(8.0f + cool * 150.0f);
    r2 = (int)(152.0f + cool * 24.0f); g2 = (int)(70.0f + cool * 66.0f); b2 = (int)(6.0f + cool * 92.0f);
    r3 = (int)(80.0f  + cool * 16.0f); g3 = (int)(34.0f + cool * 38.0f); b3 = (int)(4.0f + cool * 50.0f);
    m->c_hi   = CR_WHITE;
    m->c_rim  = RGB(r1, g1, b1);
    m->c_mid  = RGB(r2, g2, b2);
    m->c_dim  = RGB(r3, g3, b3);
    m->c_mint = FL_YELLOW;
    m->c_mdim = FL_YELLOW_DIM;
}

/* Pure 2D solid-black occluded tapered bough/horn quad (clean Wu AA silhouette without fuzzy spine/leaf clumping).
 * flags & 2: REED pulls tip taut & vertical for organic material morphing; flags & 4: dim rear horn shade. */
static PV_NOINLINE void dy2_bough(const dy2_xf_t *xf, const dy_mat_t *m,
                                  float x0, float y0, float x1, float y1,
                                  float w0, float w1, int flags)
{
    float dx, dy, len, nx, ny;
    int16_t qx[4], qy[4];
    uint16_t edge = (flags & 4) ? m->c_mid : m->c_rim;
    if (flags & 2) {
        float pull = m->reed * 0.58f;
        x1 = pv_lerp(x1, x0 + (x1 - x0) * 0.28f, pull);
        y1 = pv_lerp(y1, y0 - pv_sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) * 0.96f, pull);
    }
    dx = x1 - x0; dy = y1 - y0;
    len = pv_sqrt(dx * dx + dy * dy);
    if (len < 1.0f) return;
    nx = -dy / len; ny = dx / len;
    dy2_pt(xf, x0 + nx * w0, y0 + ny * w0, &qx[0], &qy[0]);
    dy2_pt(xf, x1 + nx * w1, y1 + ny * w1, &qx[1], &qy[1]);
    dy2_pt(xf, x1 - nx * w1, y1 - ny * w1, &qx[2], &qy[2]);
    dy2_pt(xf, x0 - nx * w0, y0 - ny * w0, &qx[3], &qy[3]);
    pv_fill_poly(qx, qy, 4, PV_BG, edge);
    /* Only add a subtle dim interior rib on thick foreground boughs at full Dryad scale */
    if (!(flags & 4) && w0 >= 3.5f && xf->sc >= 0.85f)
        dy2_seg(xf, x0, y0, x1, y1, (m->metal > 0.45f) ? m->c_mid : m->c_dim);
}

/* Pure 2D Curved 2-Segment Horn / Wing / Antler (6-vertex black-masked silhouette) */
static PV_NOINLINE void dy2_curve(const dy2_xf_t *xf, const dy_mat_t *m,
                                  const int8_t pts[3][3], int is_rear)
{
    /* pts[i] = { x, y, half_width } */
    float sx[3], sy[3], sw[3];
    int16_t px[6], py[6];
    int i;
    for (i = 0; i < 3; i++) {
        sx[i] = (float)pts[i][0];
        sy[i] = (float)pts[i][1];
        sw[i] = (float)pts[i][2] * 0.5f;
    }
    for (i = 0; i < 3; i++) {
        int i0 = i > 0 ? i - 1 : 0;
        int i1 = i < 2 ? i + 1 : 2;
        float dx = sx[i1] - sx[i0], dy = sy[i1] - sy[i0];
        float len = pv_sqrt(dx * dx + dy * dy);
        float nx = (len > 0.5f) ? (-dy / len) : 0.0f;
        float ny = (len > 0.5f) ? ( dx / len) : 1.0f;
        dy2_pt(xf, sx[i] + nx * sw[i], sy[i] + ny * sw[i], &px[i], &py[i]);
        dy2_pt(xf, sx[i] - nx * sw[i], sy[i] - ny * sw[i], &px[5 - i], &py[5 - i]);
    }
    pv_fill_poly(px, py, 6, PV_BG, is_rear ? m->c_mid : m->c_rim);
    if (!is_rear && xf->sc >= 0.85f)
        dy2_seg(xf, sx[0], sy[0], sx[1], sy[1], m->c_dim);
}

/* Sculpted 2D Warhammer Dryad Bust in canonical +x facing space (mirror via flip_x, rotate via deg)
 * model: 0=W1 Sapling-Fury, 1=W2 Branchwraith, 2=W3 Wildwood Spite-Mask */
static PV_NOINLINE void dy2_draw_bust(const dy2_xf_t *xf, const dy_mat_t *m,
                                      int model, int expr, float *out_mx, float *out_my)
{
    static const int8_t SHDR[8][2] = {
        { -12, 18 }, { 10, 19 }, { 18, 26 }, { 13, 35 },
        {  -2, 37 }, { -18, 35 }, { -25, 26 }, { -18, 20 }
    };
    static const int8_t NECK[4][2] = {
        { -7, 23 }, { 5, 22 }, { 4, 4 }, { -6, 6 }
    };
    static const int8_t SKULL[11][2] = {
        { -2, -25 }, { 11, -20 }, { 15, -12 }, { 14, -7 },
        { 19,  -3 }, { 14,   1 }, { 14,   7 }, {  6, 13 },
        { -7,   8 }, { -16, -4 }, { -14, -19 }
    };
    static const int8_t W2_WING[3][3] = {
        { -13, 21, 9 }, { -28, 6, 6 }, { -38, -22, 2 }
    };
    static const int8_t W2_CREST[3][3] = {
        { -4, -22, 9 }, { -18, -36, 6 }, { -34, -46, 2 }
    };
    static const int8_t W3_ANT_L[3][3] = {
        { -9, -20, 8 }, { -26, -34, 5 }, { -10, -49, 2 }
    };
    static const int8_t W3_ANT_R[3][3] = {
        {  9, -20, 7 }, {  24, -34, 5 }, {   9, -48, 2 }
    };
    float jaw_drop = (expr == 2) ? 6.0f : ((expr == 1) ? 1.0f : 0.0f);
    int16_t hx[11], hy[11];
    int i;

    /* 0. Optional Twin-T resonance halo behind crown */
    if (m->twint > 0.25f) {
        float hr = 24.0f * (0.74f + 0.26f * m->twint);
        uint16_t hc = (m->twint > 0.65f) ? m->c_mint : m->c_mid;
        int16_t px0 = 0, py0 = 0;
        for (i = 0; i <= 18; i++) {
            float a = (float)i * (FM_TWO_PI * (1.0f / 18.0f));
            int16_t px, py;
            dy2_pt(xf, -2.0f + pv_cos(a) * hr, -15.0f + pv_sin(a) * hr, &px, &py);
            if (i > 0) pv_line(px0, py0, px, py, hc);
            px0 = px; py0 = py;
        }
    }

    /* 1. Back / Outer Sweeping Shoulder Boughs & Rear Crown Branches (softer mid shade for depth!) */
    if (model == 0) {
        dy2_bough(xf, m, -16.0f,  20.0f, -31.0f,  -4.0f, 3.3f, 0.8f, 6);
        dy2_bough(xf, m,   2.0f, -21.0f,  15.0f, -52.0f, 3.2f, 0.8f, 6);
    } else if (model == 1) {
        dy2_curve(xf, m, W2_WING, 1);
        dy2_bough(xf, m, 6.0f, -21.0f, 21.0f, -49.0f, 3.2f, 0.8f, 6);
    } else {
        dy2_bough(xf, m, -16.0f, 19.0f, -28.0f, 2.0f, 2.6f, 0.8f, 4);
        dy2_bough(xf, m,  13.0f, 19.0f,  23.0f, 4.0f, 2.4f, 0.8f, 4);
        dy2_curve(xf, m, W3_ANT_R, 1);
    }

    /* 2. Organic Rounded Shoulders + Single Clavicle Contour + Clean Black-Masked Neck */
    dy2_poly_i8(xf, SHDR, 8, m->c_mid);
    dy2_seg(xf, 11.0f, 24.0f, -18.0f, 28.0f, m->c_dim);
    dy2_poly_i8(xf, NECK, 4, m->c_mid);
    dy2_seg(xf, -1.0f, 22.0f, -1.0f, 8.0f, m->c_dim);

    /* 3. Gaunt 3/4 Warhammer Skull Silhouette (black-masked, Wu AA) */
    for (i = 0; i < 11; i++) {
        float lx = (float)SKULL[i][0];
        float ly = (float)SKULL[i][1];
        if (i == 6) ly += jaw_drop * 0.55f;
        else if (i == 7) ly += jaw_drop;
        else if (i == 8) ly += jaw_drop * 0.35f;
        if (m->metal > 0.35f) ly += ((i & 1) ? 1.2f : -1.2f) * m->metal;
        dy2_pt(xf, lx, ly, &hx[i], &hy[i]);
    }
    pv_fill_poly(hx, hy, 11, PV_BG, m->c_rim);
    /* Crisp key-rim along forehead -> nose -> jaw */
    for (i = 1; i <= 6; i++) pv_line(hx[i], hy[i], hx[i + 1], hy[i + 1], m->c_hi);

    /* Clean sculptural brow & cheek arch + restrained 1-line material signature */
    {
        float ck_y = (expr == 1) ? -1.5f : ((expr == 2) ? 1.0f : 0.0f);
        float b_in = (expr == 1) ? -8.5f : ((expr == 2) ? -14.5f : -12.0f);
        float b_md = (expr == 1) ? -12.5f : ((expr == 2) ? -16.0f : -14.0f);
        dy2_seg(xf, 13.0f, b_in,  2.0f, b_md, m->c_hi);
        dy2_seg(xf,  2.0f, b_md, -10.0f, -13.0f, m->c_mid);
        dy2_seg(xf, 11.0f, 1.0f + ck_y, -10.0f, -2.0f + ck_y, m->c_dim);
        if (m->metal > 0.38f)
            dy2_seg(xf, 6.0f, -18.0f, -3.0f, -1.0f, m->c_mid);
        else if (m->skin > 0.40f || m->twint > 0.40f)
            dy2_seg(xf, 6.0f, -16.0f, -10.0f, -15.0f, m->c_dim);
    }

    /* 4. Fierce Spirit Eye */
    {
        float open_y = (expr == 1) ? 1.8f : ((expr == 2) ? 3.6f : 2.5f);
        float tilt = (expr == 1) ? 1.6f : ((expr == 2) ? -0.4f : -0.6f);
        int16_t ex[4], ey[4];
        dy2_pt(xf,  3.0f, -9.0f - tilt, &ex[0], &ey[0]);
        dy2_pt(xf,  8.5f, -9.0f - open_y, &ex[1], &ey[1]);
        dy2_pt(xf, 13.0f, -9.0f + tilt, &ex[2], &ey[2]);
        dy2_pt(xf,  8.0f, -9.0f + open_y, &ex[3], &ey[3]);
        pv_fill_poly(ex, ey, 4, PV_BG, expr == 2 ? m->c_mint : m->c_rim);
        pv_line(ex[0], ey[0], ex[1], ey[1], m->c_hi);
        pv_line(ex[1], ey[1], ex[2], ey[2], m->c_hi);
        if (expr == 2) {
            dy2_seg(xf, 6.5f, -9.0f, 12.2f, -9.0f, m->c_mint);
            dy2_seg(xf, 9.5f, -11.0f, 9.5f, -7.0f, m->c_hi);
        } else {
            dy2_seg(xf, 6.8f, -9.2f, 11.8f, -8.8f, m->c_hi);
        }
    }

    /* 5. Expressive Mouth / Snarl / Split-Timber Roaring Maw */
    if (expr == 0) {
        dy2_seg(xf, 5.0f, 5.5f, 14.5f, 4.5f, m->c_rim);
    } else if (expr == 1) {
        int16_t mx[4], my[4];
        dy2_pt(xf,  4.0f, 7.5f, &mx[0], &my[0]);
        dy2_pt(xf, 14.0f, 3.0f, &mx[1], &my[1]);
        dy2_pt(xf, 13.5f, 7.6f, &mx[2], &my[2]);
        dy2_pt(xf,  6.5f, 8.2f, &mx[3], &my[3]);
        pv_fill_poly(mx, my, 4, PV_BG, m->c_hi);
        dy2_seg(xf, 10.5f, 4.0f, 10.5f, 7.4f, m->c_hi);
    } else {
        int16_t mx[5], my[5];
        float bot = 12.0f + jaw_drop * 0.72f;
        dy2_pt(xf,  3.5f, 6.5f, &mx[0], &my[0]);
        dy2_pt(xf, 14.5f, 2.5f, &mx[1], &my[1]);
        dy2_pt(xf, 13.5f, bot - 1.0f, &mx[2], &my[2]);
        dy2_pt(xf,  8.5f, bot, &mx[3], &my[3]);
        dy2_pt(xf,  4.5f, bot - 2.0f, &mx[4], &my[4]);
        pv_fill_poly(mx, my, 5, PV_BG, m->c_hi);
        dy2_seg(xf,  9.5f, 3.5f,  9.5f, 7.8f, m->c_hi);
        dy2_seg(xf,  6.0f, (3.0f + bot) * 0.52f, 12.5f, (3.0f + bot) * 0.52f, m->c_mint);
    }

    /* 6. Clean Iconic Front Crown Branches (W1 / W2 / W3 — uncluttered silhouettes!) */
    if (model == 0) {
        dy2_bough(xf, m,  -6.0f, -18.0f, -29.0f, -33.0f, 3.2f, 0.8f, 0);
        dy2_bough(xf, m, -10.0f, -21.0f, -24.0f, -56.0f, 3.6f, 0.9f, 2);
        dy2_bough(xf, m,  -3.0f, -23.0f,  -4.0f, -62.0f, 3.5f, 0.9f, 2);
        dy2_bough(xf, m,  -3.5f, -42.0f,   7.0f, -57.0f, 1.8f, 0.7f, 0);
    } else if (model == 1) {
        dy2_curve(xf, m, W2_CREST, 0);
        dy2_bough(xf, m, -10.0f, -28.0f,  -8.0f, -59.0f, 2.9f, 0.8f, 2);
        dy2_bough(xf, m, -20.0f, -38.0f, -23.0f, -57.0f, 2.3f, 0.7f, 2);
    } else {
        uint16_t cleft_c = (expr == 2) ? m->c_mint : m->c_hi;
        dy2_seg(xf, 6.0f, -21.0f, 13.0f, -12.0f, cleft_c);
        dy2_bough(xf, m, -9.0f, 2.0f, -23.0f, -8.0f, 2.2f, 0.7f, 0);
        dy2_curve(xf, m, W3_ANT_L, 0);
        dy2_bough(xf, m, -19.0f, -32.0f, -30.0f, -47.0f, 1.9f, 0.7f, 0);
    }

    {
        int16_t jx, jy;
        dy2_pt(xf, 16.0f, 2.0f, &jx, &jy);
        *out_mx = (float)jx;
        *out_my = (float)jy;
    }
}

/* Crisp, vivid 2-ring Wu AA Circular Magic Wave (pass 0 = behind busts, pass 1 = in front of busts) */
static PV_NOINLINE void dy2_magic_wave(const dy_mat_t *m, float wave01, float filt01,
                                       float phase, int pass, int is_fx)
{
    int num_rings, r, k;
    float lobes, amp;
    if (wave01 < 0.04f) return;
    num_rings = (wave01 > 0.22f) ? 2 : 1;
    lobes = (float)(5 + (int)(filt01 * 6.0f + 0.5f));
    amp = (2.2f + 5.8f * wave01) * (0.55f + 0.45f * filt01);

    for (r = 0; r < num_rings; r++) {
        float u = (float)r;
        float sc_r = 0.90f + 0.12f * wave01;
        float rx = pv_lerp(is_fx ? 82.0f : 80.0f, is_fx ? 104.0f : 108.0f, u) * sc_r;
        float ry = pv_lerp(is_fx ? 50.0f : 20.0f, is_fx ?  65.0f :  30.0f, u) * sc_r;
        float cy = is_fx ? 77.0f : (108.0f + u * 4.5f);
        uint16_t col;
        float px = 0.0f, py = 0.0f;
        const int segs = 28;
        float a0 = pass ? 0.0f : FM_PI;
        float a1 = pass ? FM_PI : FM_TWO_PI;
        float ph = r ? -phase : phase;

        /* Vivid primary halo on both passes (mint at high wave, bright amber below); clean secondary outer echo */
        if (r == 0) {
            if (wave01 > 0.50f) col = pass ? m->c_mint : (wave01 > 0.68f ? m->c_mint : m->c_rim);
            else                col = pass ? m->c_rim  : m->c_mid;
        } else {
            col = pass ? ((wave01 > 0.60f) ? m->c_mdim : m->c_mid) : m->c_dim;
        }

        for (k = 0; k <= segs; k++) {
            float a = pv_lerp(a0, a1, (float)k * (1.0f / (float)segs));
            float ripple = pv_sin(a * lobes + u * 1.6f + ph) * amp;
            float sx = 120.0f + pv_cos(a) * (rx + ripple);
            float sy = cy     + pv_sin(a) * (ry + ripple * (is_fx ? 0.68f : 0.28f));
            if (k > 0) pv_linef(px, py, sx, sy, col);
            px = sx; py = sy;
        }
    }
}

/* Bold, intense High-Scream Star-Corona Energy Burst detonating between roaring jaws (Wu AA rays + glowing core) */
static PV_NOINLINE void dy2_star_burst(const dy_mat_t *m, float midx, float midy,
                                       float scream01, float drive01, float t_anim)
{
    float k, cr;
    int rays, i;
    int32_t tick;
    if (scream01 < 0.50f) return;
    k = fm_clampf((scream01 - 0.50f) * (1.0f / 0.50f), 0.0f, 1.0f);
    rays = 10 + (int)(k * 6.0f);
    tick = (int32_t)pv_floor(t_anim * 14.0f);

    for (i = 0; i < rays; i++) {
        float a = (float)i * (FM_TWO_PI / (float)rays) + 0.22f + pv_sin(t_anim * 1.5f) * 0.04f;
        float len = (15.0f + (21.0f + 9.0f * drive01) * k) * ((i & 1) ? 0.62f : 1.0f);
        float dx = pv_cos(a), dy = pv_sin(a) * 0.90f;
        float jx = (pv_hash(i * 19 + tick * 3) - 0.5f) * (3.5f + 3.0f * drive01) * k;
        float jy = (pv_hash(i * 29 + tick * 5 + 7) - 0.5f) * (3.5f + 3.0f * drive01) * k;
        float mx = midx + dx * len * 0.48f + jx;
        float my = midy + dy * len * 0.48f + jy;
        float tx = midx + dx * len;
        float ty = midy + dy * len;
        uint16_t c1 = (i & 1) ? m->c_hi : m->c_mint;
        uint16_t c2 = (i & 1) ? m->c_rim : m->c_mint;
        pv_linef(midx, midy, mx, my, c1);
        pv_linef(mx, my, tx, ty, c2);
    }

    cr = 5.5f + 6.0f * k;
    pv_linef(midx - cr, midy, midx, midy - cr, m->c_hi);
    pv_linef(midx, midy - cr, midx + cr, midy, m->c_hi);
    pv_linef(midx + cr, midy, midx, midy + cr, m->c_hi);
    pv_linef(midx, midy + cr, midx - cr, midy, m->c_hi);
    {
        float rs = pv_vp_on ? PV_VP_S : 1.0f;
        int32_t cy0 = pv_vp_on ? PV_VP_CY0 : PV_Y0;
        int32_t cy1 = pv_vp_on ? PV_VP_CY1 : (PV_Y0 + PV_H);
        cv_dot_aa_clip(pv_txf(midx), pv_tyf(midy), (2.4f + 2.2f * k) * rs, m->c_mint, cy0, cy1);
        cv_dot_aa_clip(pv_txf(midx), pv_tyf(midy), (1.4f + 1.4f * k) * rs, m->c_hi,   cy0, cy1);
    }
}

static PV_NOINLINE void draw_dryad_viz(float couple, float drive, float ratio, float filt,
                                       float wave01, float morph01, float env01, int is_fx)
{
    dy_mat_t matA, matB, matMid;
    dy2_xf_t x1, x2;
    float wA[5], wB[5], wM[5];
    float s01, r_shift, wave_phase;
    float m1x, m1y, m2x, m2y;
    int expr, i;

    dy_morph_weights(morph01, wA, wB);
    for (i = 0; i < 5; i++) wM[i] = 0.5f * (wA[i] + wB[i]);
    dy_init_mat_w(&matA, wA);
    dy_init_mat_w(&matB, wB);
    dy_init_mat_w(&matMid, wM);

    s01 = fm_clampf(couple * 0.78f + drive * 0.24f + env01 * 0.14f, 0.0f, 1.0f);
    expr = (s01 < 0.35f) ? 0 : ((s01 < 0.70f) ? 1 : 2);
    r_shift = (ratio - 0.5f) * 10.0f;
    wave_phase = pv_anim_t * (0.35f + 1.25f * wave01) * (0.25f + 0.75f * env01);

    pv_aa_on = 1u;
    /* 1. Back half of the 2D Circular Magic Wave (strictly BEHIND both Dryads!) */
    dy2_magic_wave(&matMid, wave01, filt, wave_phase, 0, is_fx);

    /* 2. OSC: intense face-to-face confrontation; FX: 2-arm rotational spiral */
    if (is_fx) {
        dy2_set(&x1,  72.0f, 66.0f + r_shift * 0.5f, 0.84f,  14.0f, 0);
        dy2_set(&x2, 168.0f, 89.0f - r_shift * 0.5f, 0.84f, 194.0f, 0);
    } else {
        dy2_set(&x1,  68.0f, 89.0f,            1.00f,  5.0f, 0);
        dy2_set(&x2, 172.0f, 88.0f - r_shift,  1.00f, -5.0f, 1);
    }
    dy2_draw_bust(&x1, &matA, 0, expr, &m1x, &m1y);
    dy2_draw_bust(&x2, &matB, 1, expr, &m2x, &m2y);

    /* 3. Star-Corona Scream Energy Burst erupting between their roaring jaws */
    dy2_star_burst(&matMid, (m1x + m2x) * 0.5f, (m1y + m2y) * 0.5f - 2.0f, s01, drive, pv_anim_t);

    /* 4. Front half of the 2D Circular Magic Wave */
    dy2_magic_wave(&matMid, wave01, filt, wave_phase, 1, is_fx);
    pv_aa_on = 0u;
}

/* =================================================== TRYADS (2D EQUILATERAL RING) === */
static PV_NOINLINE void ty_morph_weights(float morph01, float w[3][5])
{
    static const uint8_t tripA[17] = { 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 4, 4, 4, 4 };
    static const uint8_t tripB[17] = { 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 0, 0, 4 };
    static const uint8_t tripC[17] = { 0, 0, 2, 2, 1, 1, 3, 3, 2, 2, 4, 4, 3, 3, 3, 4, 4 };
    float p = fm_clampf(morph01, 0.0f, 1.0f) * 16.0f;
    int idx = (int)p;
    float f;
    int b, i;
    if (idx < 0) idx = 0;
    if (idx > 15) idx = 15;
    f = p - (float)idx;
    for (b = 0; b < 3; b++)
        for (i = 0; i < 5; i++) w[b][i] = 0.0f;
    w[0][tripA[idx]]     += 1.0f - f;
    w[0][tripA[idx + 1]] += f;
    w[1][tripB[idx]]     += 1.0f - f;
    w[1][tripB[idx + 1]] += f;
    w[2][tripC[idx]]     += 1.0f - f;
    w[2][tripC[idx + 1]] += f;
}

static PV_NOINLINE void draw_tryad_viz(float couple, float drive, float ratio, float filt,
                                       float wave01, float morph01, float env01, int is_fx)
{
    dy_mat_t mat[3], matMid;
    dy2_xf_t xA, xB, xC;
    float w[3][5], wM[5];
    float s01, rB, rC, wave_phase;
    float mx[3], my[3], cx, cy;
    int expr, i;

    ty_morph_weights(morph01, w);
    for (i = 0; i < 5; i++) wM[i] = (w[0][i] + w[1][i] + w[2][i]) * (1.0f / 3.0f);
    for (i = 0; i < 3; i++) dy_init_mat_w(&mat[i], w[i]);
    dy_init_mat_w(&matMid, wM);

    s01 = fm_clampf(couple * 0.78f + drive * 0.24f + env01 * 0.14f, 0.0f, 1.0f);
    expr = (s01 < 0.35f) ? 0 : ((s01 < 0.70f) ? 1 : 2);
    rB = pv_sin(ratio * FM_TWO_PI * 1.5f) * 5.0f;
    rC = pv_cos(ratio * FM_TWO_PI * 2.0f) * 5.0f;
    wave_phase = pv_anim_t * (0.35f + 1.25f * wave01) * (0.25f + 0.75f * env01);

    pv_aa_on = 1u;
    /* 1. Back half of the 2D Circular Magic Wave (strictly BEHIND all 3 Dryads!) */
    dy2_magic_wave(&matMid, wave01, filt, wave_phase, 0, is_fx);

    if (is_fx) {
        /* FX 3-arm 120-deg rotational triskell-swirl: busts anchor outer lobes, jaws aim inward at centre */
        float rot_off = (ratio - 0.5f) * 16.0f;
        const float d2r = FM_PI * (1.0f / 180.0f);
        float a0 = ( 10.0f + rot_off) * d2r;
        float a1 = (130.0f + rot_off) * d2r;
        float a2 = (250.0f + rot_off) * d2r;
        dy2_set(&xA, 120.0f + pv_sin(a0) * 52.0f, 78.0f - pv_cos(a0) * 38.0f, 0.66f, 108.0f + rot_off, 0);
        dy2_set(&xB, 120.0f + pv_sin(a1) * 52.0f, 78.0f - pv_cos(a1) * 38.0f, 0.66f, 228.0f + rot_off, 0);
        dy2_set(&xC, 120.0f + pv_sin(a2) * 52.0f, 78.0f - pv_cos(a2) * 38.0f, 0.66f, -12.0f + rot_off, 0);

        dy2_draw_bust(&xA, &mat[0], 2, expr, &mx[0], &my[0]);
        dy2_draw_bust(&xB, &mat[1], 1, expr, &mx[1], &my[1]);
        dy2_draw_bust(&xC, &mat[2], 0, expr, &mx[2], &my[2]);
        cx = (mx[0] + mx[1] + mx[2]) * (1.0f / 3.0f);
        cy = (my[0] + my[1] + my[2]) * (1.0f / 3.0f);
        dy2_star_burst(&matMid, cx, cy, s01, drive, pv_anim_t);
        dy2_magic_wave(&matMid, wave01, filt, wave_phase, 1, is_fx);
        pv_aa_on = 0u;
        return;
    }

    /* 2. OSC Upright 2D equilateral cyclic gaze ring (W3 back-top, W2 front-right, W1 front-left) */
    dy2_set(&xA, 118.0f, 54.0f,        0.76f,  10.0f, 0);
    dy2_set(&xB, 176.0f, 95.0f - rB,   0.86f,  -5.0f, 1);
    dy2_set(&xC,  70.0f, 98.0f - rC,   0.85f,  -7.0f, 0);

    /* Draw back apex Dryad (W3) first for crisp 2D painter occlusion */
    dy2_draw_bust(&xA, &mat[0], 2, expr, &mx[0], &my[0]);

    /* Pre-compute foreground jaw positions for mid-depth filaments + central burst */
    {
        int16_t jx, jy;
        dy2_pt(&xB, 16.0f, 2.0f, &jx, &jy); mx[1] = (float)jx; my[1] = (float)jy;
        dy2_pt(&xC, 16.0f, 2.0f, &jx, &jy); mx[2] = (float)jx; my[2] = (float)jy;
    }
    cx = (mx[0] + mx[1] + mx[2]) * (1.0f / 3.0f);
    cy = (my[0] + my[1] + my[2]) * (1.0f / 3.0f);

    /* 3. Cyclic triangular energy filaments + central Star-Corona Burst */
    if (s01 > 0.36f) {
        for (i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            pv_linef(mx[i], my[i], mx[j], my[j], (s01 > 0.70f) ? matMid.c_mdim : matMid.c_dim);
            pv_linef(mx[i], my[i], cx, cy,       (s01 > 0.70f) ? matMid.c_mint : matMid.c_mid);
        }
    }
    dy2_star_burst(&matMid, cx, cy, s01, drive, pv_anim_t);

    /* 4. Draw foreground Dryads (W2 front-right, W1 front-left) over the back apex & burst */
    dy2_draw_bust(&xB, &mat[1], 1, expr, &mx[1], &my[1]);
    dy2_draw_bust(&xC, &mat[2], 0, expr, &mx[2], &my[2]);

    /* 5. Front half of the 2D Circular Magic Wave (sweeping IN FRONT of foreground busts!) */
    dy2_magic_wave(&matMid, wave01, filt, wave_phase, 1, is_fx);
    pv_aa_on = 0u;
}

/* ================================================================ TAPE SEQUENCER VIZ === */
/* Illuminated deckled sheet of parchment + Gregorian chant neumes with horizontal
 * gate-length lines behind notes + S1 vertical stylus read head. Pure-black solid-occlusion
 * wireframe only (no fills, no textures, no horizontal staff lines). */
#ifndef FLARE_BUILD
static PV_NOINLINE void tape_viz_neume(int32_t x, int32_t y, int active, int in_erase)
{
    uint16_t col = in_erase ? PV_YF : (active ? PV_W_C : PV_Y);
    uint16_t rel = in_erase ? PV_YF : (active ? PV_G : PV_YD);

    /* Solid-black occlusion behind the neume head so it sits cleanly over its gate line */
    pv_rect(x - 2, y - 2, 5, 5, PV_BG);
    /* Broad-nib tilted medieval Gregorian punctum (5x5 footprint) */
    pv_line(x - 1, y - 2, x + 2, y - 1, col);
    pv_line(x - 2, y - 1, x + 1, y,     col);
    pv_line(x - 1, y,     x + 2, y + 1, col);
    pv_line(x - 2, y + 1, x + 1, y + 2, rel);
    pv_pset(x + 2, y - 2, rel);

    /* Sounding open wireframe diamond halo */
    if (active && !in_erase) {
        int16_t hx[4] = { (int16_t)x, (int16_t)(x + 5), (int16_t)x, (int16_t)(x - 5) };
        int16_t hy[4] = { (int16_t)(y - 5), (int16_t)y, (int16_t)(y + 5), (int16_t)y };
        pv_poly(hx, hy, 4, PV_G, 1);
    }
}

static PV_NOINLINE void tape_viz_rubric(int32_t x, int32_t y, int active, int in_erase)
{
    uint16_t col = in_erase ? PV_YF : (active ? PV_G : PV_YD);
    pv_pset(x, y - 2, col);
    pv_pset(x - 1, y - 1, col); pv_pset(x + 1, y - 1, col);
    pv_pset(x - 2, y, col);     pv_pset(x + 2, y, col);
    pv_pset(x - 1, y + 1, col); pv_pset(x + 1, y + 1, col);
    pv_pset(x, y + 2, col);
    if (active && !in_erase) pv_pset(x, y, PV_W_C);
}

static APP_MINSIZE PV_NOINLINE void draw_seq_tape_viz(const seq_t *s)
{
    const tape_state_t *tp = &s->tape;
    const int32_t yT = 24, yB = 134;
    const int32_t xStart = 12, xEnd = 226;
    const int32_t xN0 = 20, xN1 = 218;
    const int32_t yNTop = 36, yNBot = 114;
    const uint8_t len16 = (tp->len_16 >= TAPE_MIN_LEN && tp->len_16 <= TAPE_MAX_LEN) ? tp->len_16 : 16u;
    const uint32_t lt = (uint32_t)len16 * TAPE_TICKS_PER_16;
    const float phase = fm_clampf(s->clock_phase / (float)len16, 0.0f, 1.0f);
    int32_t hx = xN0 + pv_irnd((float)(xN1 - xN0) * phase);
    int32_t i, beats, min_n = 48, max_n = 84, has_more = 0;

    /* 1. Full-width parchment sheet: precomputed Flash const deckled border (0 B SRAM, 0 pv_sin/frame!) */
    static const int16_t TOP_X[26] = { 12, 21, 29, 38, 46, 55, 63, 72, 80, 89, 98, 106, 115, 123, 132, 140, 149, 158, 166, 175, 183, 192, 200, 209, 217, 226 };
    static const int16_t TOP_Y[26] = { 26, 26, 26, 26, 26, 26, 25, 25, 24, 24, 23, 22, 22, 22, 22, 22, 23, 23, 24, 25, 25, 26, 26, 26, 25, 24 };
    static const int16_t BOT_Y[26] = { 137, 136, 135, 134, 134, 133, 133, 132, 132, 132, 132, 132, 132, 133, 133, 134, 134, 135, 135, 136, 136, 136, 136, 136, 134, 133 };
    static const int16_t L_X[13] = { 12, 11, 10, 10, 10, 11, 11, 11, 10, 10, 10, 11, 12 };
    static const int16_t L_Y[13] = { 26, 35, 44, 54, 63, 72, 82, 91, 100, 109, 118, 128, 137 };
    static const int16_t R_X[13] = { 226, 227, 228, 229, 228, 227, 227, 227, 229, 229, 228, 227, 226 };
    static const int16_t R_Y[13] = { 24, 33, 42, 51, 60, 69, 78, 88, 97, 106, 115, 124, 133 };
    pv_poly(TOP_X, TOP_Y, 26, PV_Y, 0);
    pv_poly_off(TOP_X, TOP_Y, 26, 0,  3, PV_YF, 0);
    pv_poly(TOP_X, BOT_Y, 26, PV_Y, 0);
    pv_poly_off(TOP_X, BOT_Y, 26, 0, -3, PV_YF, 0);
    pv_poly(L_X, L_Y, 13, PV_Y, 0);
    pv_poly_off(L_X, L_Y, 13,  4, 0, PV_YF, 0);
    pv_poly(R_X, R_Y, 13, PV_Y, 0);
    pv_poly_off(R_X, R_Y, 13, -4, 0, PV_YF, 0);

    /* Subtle bar/beat notches strictly on outer deckle border */
    beats = (int32_t)((len16 + 3u) / 4u);
    if (beats < 2) beats = 2;
    if (beats > 16) beats = 16;
    for (i = 1; i < beats; i++) {
        int32_t bx = xN0 + ((xN1 - xN0) * i) / beats;
        pv_line(bx, yT - 1, bx, yT + 4, PV_YD);
        pv_line(bx, yB - 4, bx, yB + 1, PV_YD);
    }

    /* Single O(N) pitch-span + backward NOTE_ON->NOTE_OFF pairing pass (eliminates O(N^2) scans & divides!) */
    if (s->store_kind == 1u && tp->n_ev > 0u) {
        uint16_t n_ev = tp->n_ev <= TAPE_MAX_EV ? tp->n_ev : (uint16_t)TAPE_MAX_EV;
        int16_t next_off[128];
        int16_t off_idx[TAPE_MAX_EV]; /* -1 = unclosed, else index of matched NOTE_OFF */
        uint32_t x_mul = (((uint32_t)(xN1 - xN0) << 16) + (lt >> 1)) / lt;
        int32_t y_span, y_mul;

        for (i = 0; i < 128; i++) next_off[i] = -1;
        for (i = (int32_t)n_ev - 1; i >= 0; i--) {
            const tape_ev_t *ev = &tp->ev[i];
            if ((uint32_t)ev->pos >= lt) has_more = 1;
            if (ev->type == TAPE_EV_NOTE_OFF && ev->a < 128u) {
                next_off[ev->a] = (int16_t)i;
            } else if (ev->type == TAPE_EV_NOTE_ON && ev->a < 128u) {
                off_idx[i] = next_off[ev->a];
                next_off[ev->a] = -1;
                if ((uint32_t)ev->pos < lt) {
                    int32_t n = (int32_t)ev->a;
                    if (n < min_n) min_n = n;
                    if (n > max_n) max_n = n;
                }
            }
        }
        if (max_n - min_n < 12) { min_n -= 6; max_n += 6; }
        y_span = max_n - min_n;
        y_mul = (((yNBot - yNTop) << 12) + (y_span >> 1)) / y_span;

        /* Pass 1: Horizontal gate-length lines BEHIND notes */
        for (i = 0; i < (int32_t)n_ev; i++) {
            const tape_ev_t *ev = &tp->ev[i];
            int32_t x0, x1, ny;
            int16_t oi = off_idx[i];
            int has_off = (oi >= 0), clipped = 0, active = 0, in_erase;
            uint32_t off_pos;
            uint16_t gcol;
            if (ev->type != TAPE_EV_NOTE_ON || (uint32_t)ev->pos >= lt) continue;
            off_pos = has_off ? (uint32_t)tp->ev[oi].pos : (s->running ? (uint32_t)tp->pos_u16 : ((uint32_t)ev->pos + 256u));
            if (off_pos >= lt) { off_pos = lt; clipped = 1; }
            x0 = xN0 + (int32_t)(((uint32_t)ev->pos * x_mul) >> 16);
            x1 = xN0 + (int32_t)((off_pos * x_mul) >> 16);
            ny = yNBot - ((((int32_t)ev->a - min_n) * y_mul) >> 12);
            if (s->running) {
                if ((ev->flags & TAPE_FLAG_UI_MSK) > 0u) active = 1;
                else if (clipped) active = (tp->pos_u16 >= ev->pos);
                else if (off_pos != (uint32_t)ev->pos) {
                    int32_t d_cur = (int32_t)tp->pos_u16 - (int32_t)ev->pos;
                    int32_t d_off = (int32_t)off_pos - (int32_t)ev->pos;
                    if (d_cur < 0) d_cur += (int32_t)lt;
                    if (d_off < 0) d_off += (int32_t)lt;
                    if (d_cur < d_off) active = 1;
                }
            }
            in_erase = (tp->erase_n_on != 0u) && (x0 > hx - 9 && x0 < hx + 9);
            gcol = in_erase ? PV_YF : (active ? PV_G : PV_YD);
            if (x1 >= x0) {
                if (x1 > x0 + 2) {
                    pv_line(x0 + 2, ny, x1, ny, gcol);
                    if (!clipped) pv_line(x1, ny - 1, x1, ny + 1, gcol);
                }
            } else {
                pv_line(x0 + 2, ny, xN1, ny, gcol);
                pv_line(xN0, ny, x1, ny, gcol);
                pv_line(x1, ny - 1, x1, ny + 1, gcol);
            }
        }

        /* Pass 2: Gregorian square/lozenge neume dots cleanly in front of gate lines */
        for (i = 0; i < (int32_t)n_ev; i++) {
            const tape_ev_t *ev = &tp->ev[i];
            int32_t x0, ny;
            int16_t oi = off_idx[i];
            int has_off = (oi >= 0), clipped = 0, active = 0, in_erase;
            uint32_t off_pos = has_off ? (uint32_t)tp->ev[oi].pos : (uint32_t)ev->pos;
            if (ev->type != TAPE_EV_NOTE_ON || (uint32_t)ev->pos >= lt) continue;
            if (has_off && off_pos >= lt) { off_pos = lt; clipped = 1; }
            x0 = xN0 + (int32_t)(((uint32_t)ev->pos * x_mul) >> 16);
            ny = yNBot - ((((int32_t)ev->a - min_n) * y_mul) >> 12);
            if (s->running) {
                if ((ev->flags & TAPE_FLAG_UI_MSK) > 0u) active = 1;
                else if (clipped) active = (tp->pos_u16 >= ev->pos);
                else if (has_off && off_pos != (uint32_t)ev->pos) {
                    int32_t d_cur = (int32_t)tp->pos_u16 - (int32_t)ev->pos;
                    int32_t d_off = (int32_t)off_pos - (int32_t)ev->pos;
                    if (d_cur < 0) d_cur += (int32_t)lt;
                    if (d_off < 0) d_off += (int32_t)lt;
                    if (d_cur < d_off) active = 1;
                }
            }
            in_erase = (tp->erase_n_on != 0u) && (x0 > hx - 9 && x0 < hx + 9);
            tape_viz_neume(x0, ny, active, in_erase);
        }

        /* Pass 3: Bottom-margin rubrication diamonds for recorded parameter events */
        for (i = 0; i < (int32_t)n_ev; i++) {
            const tape_ev_t *ev = &tp->ev[i];
            int32_t px;
            int active, in_erase;
            if (ev->type != TAPE_EV_PARAM || (uint32_t)ev->pos >= lt) continue;
            px = xN0 + (int32_t)(((uint32_t)ev->pos * x_mul) >> 16);
            active = (s->running && (ev->flags & TAPE_FLAG_UI_MSK) > 0u);
            in_erase = (tp->erase_p_on != 0u) && (px > hx - 9 && px < hx + 9);
            tape_viz_rubric(px, yB - 9, active, in_erase);
        }
    }

    /* Subtle ochre continuation chevron on the right tail when preserved events lie beyond current LENGTH */
    if (has_more) {
        int32_t cy = (yT + yB) / 2;
        pv_line(xEnd + 5, cy - 4, xEnd + 8, cy, PV_YD);
        pv_line(xEnd + 8, cy, xEnd + 5, cy + 4, PV_YD);
    }

    /* 2. S1 Vertical Read Head (dashed vertical line + top & bottom diamond cursor nibs) */
    {
        uint16_t headCol = s->recording ? CR_RED : (s->running ? PV_W_C : PV_YD);
        uint16_t lineCol = s->recording ? CR_RED : PV_YD;
        int16_t tdx[4] = { (int16_t)hx, (int16_t)(hx + 3), (int16_t)hx, (int16_t)(hx - 3) };
        int16_t tdy[4] = { (int16_t)(yT + 1), (int16_t)(yT + 5), (int16_t)(yT + 9), (int16_t)(yT + 5) };
        int16_t bdx[4] = { (int16_t)hx, (int16_t)(hx + 2), (int16_t)hx, (int16_t)(hx - 2) };
        int16_t bdy[4] = { (int16_t)(yB - 1), (int16_t)(yB - 4), (int16_t)(yB - 7), (int16_t)(yB - 4) };
        pv_dlinef((float)hx, (float)(yT + 8), (float)hx, (float)(yB - 6), lineCol);
        pv_poly(tdx, tdy, 4, headCol, 1);
        pv_poly(bdx, bdy, 4, headCol, 1);
    }

    /* Live erase-head brackets around playhead while ERASE N / ERASE P / CLEAR toggle is ON */
    if (tp->erase_n_on || tp->erase_p_on) {
        int32_t ey0 = tp->erase_n_on ? (yT + 10) : (yB - 14);
        int32_t ey1 = tp->erase_p_on ? (yB - 4)  : (yB - 16);
        int32_t exL = hx - 8, exR = hx + 8;
        if (exL < xStart + 4) exL = xStart + 4;
        if (exR > xEnd - 4)   exR = xEnd - 4;
        pv_line(exL, ey0, exL, ey1, PV_Y);
        pv_line(exR, ey0, exR, ey1, PV_Y);
        pv_line(exL, ey0, exL + 3, ey0, PV_Y);
        pv_line(exR - 3, ey0, exR, ey0, PV_Y);
        pv_line(exL, ey1, exL + 3, ey1, PV_Y);
        pv_line(exR - 3, ey1, exR, ey1, PV_Y);
    }
}

#endif /* !FLARE_BUILD */

/* =================================================== 31. SWARMZ (15x MIGRATING FLOCK + FROZEN SHADOWS) === */
typedef struct { float shape, spread, xmod, mod, by, spd, h1, h2; } swarmz_v_t;

static PV_NOINLINE void swarmz_pt(const swarmz_v_t *v, int i, float tau, float *ox, float *oy)
{
    float sp = v->spread;
    float x = pv_frac((tau * v->spd + v->h2 * 310.0f + (float)i * 37.0f) * (1.0f / 300.0f)) * 300.0f - 24.0f;
    float y = v->by;
    if (i || sp >= 0.015f) {
        y += pv_sin(tau * (14.8f + v->h1 * 18.2f) + x * 0.04f + (float)i * 1.7f) * (6.0f + 16.0f * sp);
        if (v->xmod > 0.01f)
            y += pv_sin(tau * (47.0f + v->h2 * 73.0f) + (float)i * 2.3f) * v->xmod * (6.0f + 15.0f * v->mod);
    }
    *ox = x; *oy = y;
}

static PV_NOINLINE void swarmz_bird(const swarmz_v_t *v, float x, float y, float sz,
                                    float tau, int i, uint16_t col)
{
    float lx[4], ly[4];
    float sh = v->shape;
    float ph = pv_sin(tau * (34.0f + v->xmod * 28.0f) + (float)i * 1.7f);
    float u = (sh < 0.5f) ? (sh * 2.0f) : 1.0f;
    float wy = sz * pv_lerp(0.45f, 1.18f - ph * 0.40f * (1.0f - sh * 0.55f), u);
    lx[0] = sz * 1.2f; ly[0] = 0.0f;
    lx[1] = sz * pv_lerp(-0.35f, 0.12f, sh); ly[1] = -wy;
    lx[2] = sz * pv_lerp(-1.15f, -0.95f, sh); ly[2] = sz * 0.28f * (1.0f - u);
    lx[3] = lx[1]; ly[3] = wy * pv_lerp(0.45f, 1.0f, u);
    pv_xf_poly(x, y, 1.0f, (y - v->by) * 0.018f, lx, ly, 4, col);
}

static PV_NOINLINE void draw_swarmz_viz(float tilt, float mod)
{
    static const uint8_t RIDX[8] = { 0, 1, 2, 3, 5, 6, 8, 11 };
    float k[4], rr[16], ra[16], nx[18], ny[18];
    swarmz_v_t v;
    float t, pulse;
    int32_t k_now;
    int n, nd = 0, i, s;

    (void)pv_begin_frame(k, 1, 0);
    v.shape = k[0]; v.spread = k[1]; v.xmod = k[3]; v.mod = mod;
    t = pv_anim_t; pulse = pv_hit_env;
    voice_riftia_spectrum(0.5f, 0.0f, k[2], 0.0f, 0.0f, rr, ra);
    n = (v.spread < 0.015f) ? 1 : (8 + pv_irnd(v.spread * 9.0f));
    k_now = (int32_t)pv_floor(t * (1.0f / 0.036f));

    for (i = 0; i < n; i++) {
        int lane = i & 7;
        float ratio = rr[RIDX[lane]];
        float u = (float)lane * (1.0f / 7.0f);
        float w = lane ? fm_clampf(v.spread * 6.5f, 0.0f, 1.0f) * pv_lerp(0.45f * (1.0f - u) * (1.0f - 0.5f * u), 0.30f + 0.75f * u, tilt)
                       : fm_clampf(1.15f - tilt * 0.72f, 0.35f, 1.0f);
        float x, y, px, py, sz;
        uint16_t col;
        if (lane && w < 0.07f) continue;

        v.h1 = pv_hash(i * 13 + 5);
        v.h2 = pv_hash(i * 29 + 11);
        v.by = PV_CY - (((ratio - 1.0f) / (ratio + 1.4f)) - 0.36f) * 132.0f * v.spread;
        v.spd = 420.0f + (i ? (ratio * 105.0f + v.h1 * 240.0f) : 210.0f) * (0.55f + 0.65f * v.spread);

        swarmz_pt(&v, i, t, &x, &y);
        sz = (i ? (3.8f + w * 2.5f) : 6.6f) + pulse * 1.4f;
        col = (v.xmod > 0.55f && mod > 0.55f && (i % 3) == 0) ? PV_G
            : ((w > 0.68f || pulse > 0.45f) ? PV_W_C : (w > 0.35f ? PV_Y : PV_YD));

        /* Stationary CRT-phosphor thread tracing exact past oscillating path */
        px = x; py = y;
        for (s = 1; s <= (i ? 7 : 10); s++) {
            float sx, sy;
            swarmz_pt(&v, i, t - (float)s * 0.017f, &sx, &sy);
            if (fm_fabsf(px - sx) > 85.0f) break;
            pv_linef(px, py, sx, sy, s <= 3 ? PV_YD : PV_YF);
            px = sx; py = sy;
        }

        /* 3 static world-space frozen shutter shadows sitting on the path */
        for (s = 3; s >= 1; s--) {
            float ts = (float)(k_now - s + 1) * 0.036f;
            float age = (t - ts) * (1.0f / 0.115f);
            float sx, sy;
            if (age < 0.0f || age > 1.0f) continue;
            swarmz_pt(&v, i, ts, &sx, &sy);
            swarmz_bird(&v, sx, sy, sz * 0.90f, ts, i, age < 0.45f ? PV_YD : PV_YF);
        }

        swarmz_bird(&v, x, y, sz, t, i, col);
        if (v.shape > 0.68f) pv_circ_out(x, y, sz * 0.30f * (v.shape * 2.0f - 1.0f), col);
        nx[nd] = x; ny[nd] = y; nd++;
    }

    if (v.xmod > 0.08f && nd > 1) {
        float lim = 46.0f + v.xmod * 46.0f;
        int32_t ft = (int32_t)(t * 36.0f);
        for (i = 0; i < nd - 1; i++) {
            float dx = nx[i + 1] - nx[i], dy = ny[i + 1] - ny[i];
            if (dx * dx + dy * dy < lim * lim) {
                float mx = (nx[i] + nx[i + 1]) * 0.5f, my = (ny[i] + ny[i + 1]) * 0.5f;
                if (mod < 0.78f) {
                    pv_linef(nx[i], ny[i], nx[i + 1], ny[i + 1], PV_YD);
                    if (mod >= 0.45f) pv_circ_out(mx, my, 2.0f + v.xmod * 4.5f, PV_G);
                } else {
                    float jx = mx + (pv_hash(ft + i * 7) - 0.5f) * 14.0f * v.xmod;
                    float jy = my + (pv_hash(ft + i * 13) - 0.5f) * 14.0f * v.xmod;
                    pv_linef(nx[i], ny[i], jx, jy, PV_G);
                    pv_linef(jx, jy, nx[i + 1], ny[i + 1], PV_Y);
                }
            }
        }
    }
}



