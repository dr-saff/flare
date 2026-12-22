/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 the Crescent project */
/* Live animated 240x154 visualizations for FX_SAP (5 botanical sap/resin algorithms):
 *   0 LATEX : Gnarled cracked bark plates & elastic stretched latex/amber threads
 *   1 WOUND : Weeping canker with phase-shredded core & fixed furrow-like flowing resin rivers
 *   2 CONE  : Gnarled woody pinecone with 3D Fibonacci scales & drippy sap rivulets
 *   3 SLICE : Fluted saw-cut stump with live Core-2 3D Lorenz wood veins & furrow-locked sap rivers
 *   4 BURL  : Knotted tree burl framing a barberpole amber whirlpool & dripping hollow drain
 *
 * Included from crescent/app.c right after plaity_viz.h (reuses PV_* palette and pv_* primitives).
 * Strict single-precision float only, compact -Oz/minsize helpers, zero extra static SRAM. */
#pragma once

#define SAP_YM    RGB(196, 86, 4)  /* mid orange resin between PV_YD and PV_Y */
#define SAP_BK_HI RGB(132, 62, 14) /* primary bark wireframe outline (Flare warm copper) */
#define SAP_BK_MD RGB(88, 40, 10)  /* secondary bark ridge / furrow wireframe */
#define SAP_BK_LO RGB(50, 22, 6)   /* soft recessed bark grain / cross-scar wire */

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define SAPV_ATTR __attribute__((noinline, minsize))
#endif
#endif
#ifndef SAPV_ATTR
#define SAPV_ATTR PV_NOINLINE
#endif

static SAPV_ATTR float sapv_noise1(float x, int32_t seed)
{
    int32_t xi = (int32_t)pv_floor(x);
    float f = x - (float)xi;
    float u = f * f * (3.0f - 2.0f * f);
    return pv_lerp(pv_hash(xi * 37 + seed), pv_hash((xi + 1) * 37 + seed), u);
}

static SAPV_ATTR void sapv_ellip(int32_t cx, int32_t cy, int32_t rx, int32_t ry, uint16_t col)
{
    int32_t dy;
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;
    for (dy = -ry; dy <= ry; dy++) {
        float u = (float)dy / (float)ry;
        float r2 = 1.0f - u * u;
        int32_t dx = r2 > 0.0f ? (int32_t)pv_floor((float)rx * pv_sqrt(r2)) : 0;
        pv_rect(cx - dx, cy + dy, dx * 2 + 1, 1, col);
    }
}

static SAPV_ATTR void sapv_line2(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t col, int thick)
{
    pv_line(x0, y0, x1, y1, col);
    if (thick >= 2) pv_line(x0 + 1, y0, x1 + 1, y1, col);
    if (thick >= 3) pv_line(x0, y0 + 1, x1, y1 + 1, col);
}

/* Shared non-elastic flowing sap river renderer used by both SLICE (#4) and WOUND (#2):
 * Once sap carves a wood/bark channel, the dark wet riverbed stays permanently in that exact path
 * while swollen golden amber surges with trailing wet gleam glide monotonically downward. */
static SAPV_ATTR void sapv_draw_river(const int16_t *px, const int16_t *py, int n,
                                      int thick, float t, float speed, float phase,
                                      float hit, int sput_dim, int mint_head)
{
    int i, b;
    if (n < 2) return;
    /* Permanent wet dark-amber & mid-amber riverbed along the fixed wood channel */
    for (i = 0; i < n - 1; i++) {
        sapv_line2(px[i] + 1, py[i] + 1, px[i + 1] + 1, py[i + 1] + 1, PV_YD, thick >= 2 ? 2 : 1);
        sapv_line2(px[i], py[i], px[i + 1], py[i + 1], SAP_YM, thick >= 2 ? 2 : 1);
    }
    /* Two viscous golden amber surges gliding monotonically down the fixed riverbed */
    for (b = 0; b < 2; b++) {
        float u = pv_frac(t * speed + phase + (float)b * 0.51f);
        float fidx = u * (float)(n - 1);
        int i0 = (int)pv_floor(fidx);
        float fr;
        int32_t bx, by, br;
        int ts, ti;
        uint16_t scol = sput_dim ? SAP_YM : PV_Y;
        if (i0 < 0) i0 = 0;
        if (i0 > n - 2) i0 = n - 2;
        fr = fidx - (float)i0;
        bx = pv_irnd(pv_lerp((float)px[i0], (float)px[i0 + 1], fr));
        by = pv_irnd(pv_lerp((float)py[i0], (float)py[i0 + 1], fr));
        /* Bright wet trailing gleam directly behind the surge crest (strictly inside channel) */
        ts = i0 - 3;
        if (ts < 0) ts = 0;
        for (ti = ts; ti < i0; ti++)
            sapv_line2(px[ti], py[ti], px[ti + 1], py[ti + 1], scol, thick >= 2 ? 2 : 1);
        sapv_line2(px[i0], py[i0], bx, by, scol, thick >= 2 ? 2 : 1);
        /* Swollen fluid crest riding down the groove */
        br = (int32_t)pv_floor(1.4f + (float)thick * 0.55f + hit * 0.7f);
        sapv_ellip(bx, by, br, br + 1, scol);
        if (!sput_dim)
            pv_pset(bx - 1, by - 1, (mint_head && b == 0) ? PV_G : PV_W_C);
    }
}

/* Shared organic craggy/warped closed polar ring helper (reused by WOUND, SLICE, and BURL for Flash compactness). */
static SAPV_ATTR void sapv_ring(float cx, float cy, float rx, float ry, int segs,
                                float a1, float f1, float p1, float a2, float f2, float p2,
                                float rot, uint16_t col, int thick)
{
    int a;
    int32_t lx = 0, ly = 0;
    float inv = FM_TWO_PI / (float)segs;
    float dc = pv_cos(inv), ds = pv_sin(inv);
    float c = pv_cos(rot), s = pv_sin(rot);
    for (a = 0; a <= segs; a++) {
        float th = (float)a * inv + rot;
        float w = 1.0f + a1 * pv_sin(th * f1 + p1) + a2 * pv_cos(th * f2 + p2);
        int32_t nx = pv_irnd(cx + c * rx * w);
        int32_t ny = pv_irnd(cy + s * ry * w);
        float nc = c * dc - s * ds;
        float ns = s * dc + c * ds;
        c = nc; s = ns;
        if (a > 0) sapv_line2(lx, ly, nx, ny, col, thick);
        lx = nx; ly = ny;
    }
}

/* 0 LATEX (1D): Gnarled cracked bark plates shearing apart with elastic stretched latex/amber threads */
static SAPV_ATTR void sapv_draw_latex(float t, float k0, float k1, float k2, float hit)
{
    static const int16_t P_BASE[4] = {-4, 52, 102, 156};
    static const int16_t P_W[4]    = {54, 46, 50, 92};
    static const int32_t P_SEED[4] = {11, 29, 53, 79};
    int16_t pL[4][27], pR[4][27];
    float gap = 13.0f + k0 * 17.0f;
    float shear = (k1 * 11.0f + hit * 9.0f) * pv_sin(t * (2.4f + k1 * 5.5f));
    float shifts[4];
    int p, r, s, f, sc;

    shifts[0] = 0.0f;
    shifts[1] = gap + shear * 0.55f;
    shifts[2] = gap * 2.0f - shear * 0.45f;
    shifts[3] = gap * 3.0f + shear * 0.30f;

    /* Fractured jagged bark edge profiles (stepY = 6 -> 27 rows cover 0..156) */
    for (p = 0; p < 4; p++) {
        for (r = 0; r < 27; r++) {
            float y = (float)(r * 6);
            float jl = (sapv_noise1(y * 0.055f, P_SEED[p]) - 0.5f) * 14.0f
                     + (pv_hash(r * 13 + P_SEED[p]) - 0.5f) * 3.5f;
            float jr = (sapv_noise1(y * 0.055f, P_SEED[p] + 7) - 0.5f) * 14.0f
                     + (pv_hash(r * 17 + P_SEED[p]) - 0.5f) * 3.5f;
            pL[p][r] = (int16_t)pv_irnd((float)P_BASE[p] + shifts[p] + jl);
            pR[p][r] = (int16_t)pv_irnd((float)(P_BASE[p] + P_W[p]) + shifts[p] + jr);
        }
    }

    /* Tangled elastic latex & amber threads bridging the crooked fissures */
    for (p = 0; p < 3; p++) {
        for (s = 0; s < 11; s++) {
            int r0 = 1 + (int)(pv_hash(p * 41 + s * 7) * 24.0f);
            int r1 = r0 + (int)pv_irnd((pv_hash(p * 41 + s * 11) - 0.5f) * 3.0f);
            int32_t x0, y0, x1, y1, mx, my, bx, by;
            float sag, vib;
            uint16_t col;
            if (r1 < 1) r1 = 1;
            if (r1 > 25) r1 = 25;
            x0 = pR[p][r0] - 2; y0 = r0 * 6;
            x1 = pL[p + 1][r1] + 2; y1 = r1 * 6;
            if (x1 <= x0 + 2) continue;
            sag = 3.0f + pv_hash(p * 19 + s) * 10.0f;
            vib = pv_sin(t * (7.0f + (float)s * 1.9f + k1 * 18.0f) + (float)p * 2.1f) * (k1 * 5.5f * (0.3f + hit));
            mx = (x0 + x1) / 2;
            my = (y0 + y1) / 2 + pv_irnd(sag + vib);
            col = (s % 3 == 0) ? PV_W_C : ((s % 3 == 1) ? PV_Y : SAP_YM);
            pv_line(x0, y0 + 1, mx, my + 1, PV_YD);
            pv_line(mx, my + 1, x1, y1 + 1, PV_YD);
            sapv_line2(x0, y0, mx, my, col, (s % 4 == 0) ? 2 : 1);
            sapv_line2(mx, my, x1, y1, col, (s % 4 == 0) ? 2 : 1);
            if (s % 3 == 0) {
                float bu = 0.25f + 0.5f * (0.5f + 0.5f * pv_sin(t * (1.2f + (float)s * 0.2f) + (float)p));
                float omt = 1.0f - bu;
                bx = pv_irnd(omt * omt * (float)x0 + 2.0f * omt * bu * (float)mx + bu * bu * (float)x1);
                by = pv_irnd(omt * omt * (float)y0 + 2.0f * omt * bu * (float)my + bu * bu * (float)y1);
                sapv_ellip(bx, by + 1, 2, 2, col);
                if (fm_fabsf(k2 - 0.5f) > 0.22f) pv_pset(bx, by, PV_G);
            }
        }
    }

    /* Gnarled bark plates: pure-black solid occlusion behind latex threads + warm wireframe furrows & rims */
    for (p = 0; p < 4; p++) {
        for (r = 0; r < 26; r++) {
            int32_t y0 = r * 6, dy;
            for (dy = 0; dy < 6; dy++) {
                float u = (float)dy * (1.0f / 6.0f);
                int32_t lx = pv_irnd(pv_lerp((float)pL[p][r], (float)pL[p][r + 1], u));
                int32_t rx = pv_irnd(pv_lerp((float)pR[p][r], (float)pR[p][r + 1], u));
                if (rx > lx) pv_rect(lx, y0 + dy, rx - lx, 1, PV_BG);
            }
        }
        /* Vertical bark grain & recessed furrow wires */
        for (f = 1; f <= 3; f++) {
            float fu = (float)f * 0.25f;
            int32_t px0 = 0, py0 = 0;
            for (r = 0; r < 27; r++) {
                int32_t fx = pv_irnd(pv_lerp((float)pL[p][r], (float)pR[p][r], fu)
                                     + (sapv_noise1((float)r * 0.45f, P_SEED[p] + f * 13) - 0.5f) * 6.0f);
                int32_t fy = r * 6;
                if (r > 0) pv_line(px0, py0, fx, fy, (f & 1) ? SAP_BK_MD : SAP_BK_LO);
                px0 = fx; py0 = fy;
            }
        }
        /* Horizontal bark lenticel check wires */
        for (sc = 0; sc < 7; sc++) {
            int rr = 1 + (int)(pv_hash(P_SEED[p] + sc * 19) * 24.0f);
            int32_t sx = pv_irnd(pv_lerp((float)(pL[p][rr] + 5), (float)(pR[p][rr] - 10), pv_hash(P_SEED[p] + sc * 23)));
            int32_t sl = 4 + (int)(pv_hash(P_SEED[p] + sc * 31) * 8.0f);
            pv_line(sx, rr * 6, sx + sl, rr * 6 + 1, SAP_BK_LO);
        }
        /* Crisp warm-wood fracture rims */
        for (r = 0; r < 26; r++) {
            pv_line(pL[p][r], r * 6, pL[p][r + 1], (r + 1) * 6, SAP_BK_HI);
            pv_line(pR[p][r], r * 6, pR[p][r + 1], (r + 1) * 6, SAP_BK_MD);
        }
    }
}

/* 1 WOUND (2C): Weeping canker with audio-rate ghost-multiply shred & non-elastic flowing resin rivers */
static SAPV_ATTR void sapv_draw_wound(float t, float k0, float k1, float k2, float k3, float hit)
{
    const float cx = 120.0f, cy = 70.0f;
    float mul = k1, mod = k3;
    int b, y, ring, m, dy, i, s;
    int32_t r_core;
    (void)k0; (void)k2;

    /* Pure-black wireframe bark grain deflecting around the wound */
    for (b = 0; b < 20; b++) {
        float bx0 = 18.0f + (float)b * 10.6f + (pv_hash(b * 7) - 0.5f) * 4.0f;
        uint16_t col = (b % 3 == 0) ? SAP_BK_MD : SAP_BK_LO;
        int32_t lx = 0, ly = 0;
        for (y = 0; y <= PV_H; y += 7) {
            float dx = bx0 - cx, ddy = (float)y - cy;
            float dist = pv_sqrt(dx * dx * 0.52f + ddy * ddy);
            float push = dist < 68.0f ? pv_sin((1.0f - dist * (1.0f / 68.0f)) * 1.5707963f) * (dx >= 0.0f ? 18.0f : -18.0f) : 0.0f;
            float grain = (sapv_noise1((float)y * 0.06f, b * 17) - 0.5f) * 5.0f;
            int32_t nx = pv_irnd(bx0 + push + grain);
            if (y > 0) pv_line(lx, ly, nx, y, col);
            lx = nx; ly = y;
        }
    }
    for (m = 0; m < 10; m++) {
        float mx = 22.0f + pv_hash(m * 13) * 196.0f;
        float my = 10.0f + pv_hash(m * 29) * 134.0f;
        if (pv_sqrt((mx - cx) * (mx - cx) * 0.56f + (my - cy) * (my - cy)) > 48.0f)
            pv_line(pv_irnd(mx) - 3, pv_irnd(my), pv_irnd(mx) + 4, pv_irnd(my) + 1, SAP_BK_LO);
    }

    /* Craggy concentric bark callus lips in warm wood wireframe */
    for (ring = 5; ring >= 1; ring--) {
        uint16_t crest = (ring == 1) ? SAP_YM : (ring <= 3 ? SAP_BK_HI : SAP_BK_MD);
        sapv_ring(cx, cy, 20.0f + (float)ring * 11.5f, 13.0f + (float)ring * 7.8f, 44,
                  0.11f, 4.0f, (float)ring * 1.4f, 0.07f, 7.0f, -(float)ring, 0.0f,
                  crest, 1);
    }

    /* Glossy weeping central blur with horizontal audio-rate ghost-multiply tears */
    r_core = (int32_t)pv_floor(21.0f + hit * 6.0f);
    for (dy = -r_core; dy <= r_core; dy++) {
        float u = (float)dy / (float)r_core;
        float ej = 0.85f + 0.25f * sapv_noise1((float)(dy + 40) * 0.22f, 91);
        float r2 = 1.0f - u * u;
        int32_t hw = r2 > 0.0f ? pv_irnd(pv_sqrt(r2) * ((float)r_core * 1.28f) * ej) : 1;
        float wave = pv_sin((float)dy * (0.22f + mod * 0.85f) - t * (4.0f + mod * 22.0f));
        int32_t tear = pv_irnd(wave * mul * 15.0f * (0.32f + hit));
        uint16_t col = (fm_fabsf(wave) > 0.72f && mul > 0.4f) ? PV_W_C : ((dy & 1) ? SAP_YM : PV_Y);
        pv_rect((int32_t)cx - hw - 2 + tear / 2, (int32_t)cy + dy, (hw + 2) * 2, 1, PV_YD);
        pv_rect((int32_t)cx - hw + tear, (int32_t)cy + dy, hw * 2, 1, col);
    }

    /* 8 irregular fixed resin rivers emerging from ALL AROUND the central weeping blur
     * (uses exact same non-elastic flowing river physics as SLICE #4!). */
    {
        static const float ANG[8]   = {2.75f, 2.28f, 1.92f, 1.62f, 1.38f, 1.02f, 0.52f, -0.25f};
        static const float SPD[8]   = {0.16f, 0.21f, 0.13f, 0.24f, 0.15f, 0.19f, 0.14f,  0.11f};
        static const float LEN[8]   = {54.0f, 62.0f, 68.0f, 74.0f, 56.0f, 64.0f, 54.0f, 42.0f};
        static const float CRV[8]   = {-8.0f, -6.0f, -3.0f,  2.0f,  4.0f,  6.0f,  8.0f, 10.0f};
        static const float PH[8]    = {0.12f, 0.48f, 0.77f, 0.05f, 0.63f, 0.31f, 0.85f, 0.54f};
        static const uint8_t THK[8] = {1, 2, 1, 2, 1, 2, 1, 1};
        int16_t rpx[11], rpy[11];
        for (i = 0; i < 8; i++) {
            float sx = cx + pv_cos(ANG[i]) * ((float)r_core * 1.08f);
            float sy = cy + pv_sin(ANG[i]) * ((float)r_core * 0.82f);
            for (s = 0; s <= 10; s++) {
                float su = (float)s * 0.1f;
                float hug = pv_sin(su * FM_PI) * CRV[i] + pv_sin(su * 4.5f + (float)i * 2.3f) * 2.0f;
                rpx[s] = (int16_t)pv_irnd(sx + hug);
                rpy[s] = (int16_t)pv_irnd(fm_clampf(sy + su * LEN[i], 0.0f, (float)(PV_H - 2)));
            }
            sapv_ellip(rpx[0], rpy[0], THK[i] + 1, 2, PV_Y);
            sapv_draw_river(rpx, rpy, 11, (int)THK[i], t, SPD[i], PH[i], hit, 0, i == 3);
        }
    }
}

/* 2 CONE (3A): Pure-black wireframe woody pinecone with 3D Fibonacci scales & drippy amber sap */
static SAPV_ATTR void sapv_draw_cone(float t, float k0, float k1, float k2, float k3, float hit)
{
    const float cx = 120.0f;
    float freq = 1.6f + k0 * 12.0f, idx = k1;
    int is_sh = k3 > 0.58f;
    int n, r, j, i, ndrips = 0;
    int16_t dx_a[10], dy_a[10];
    float dside[10];
    int32_t dseed[10];
    uint8_t dbot[10];
    (void)k2;

    /* Knobby woody pine branch (pure wireframe) & asymmetric pine needle fans */
    for (n = 0; n < 12; n++) {
        float u0 = (float)n / 12.0f, u1 = (float)(n + 1) / 12.0f;
        int32_t x0 = pv_irnd(46.0f + u0 * 152.0f), y0 = pv_irnd(12.0f + pv_sin(u0 * FM_PI) * 5.0f - u0 * 5.0f);
        int32_t x1 = pv_irnd(46.0f + u1 * 152.0f), y1 = pv_irnd(12.0f + pv_sin(u1 * FM_PI) * 5.0f - u1 * 5.0f);
        pv_line(x0, y0 - 1, x1, y1 - 1, SAP_BK_HI);
        pv_line(x0, y0 + 2, x1, y1 + 2, SAP_BK_MD);
    }
    for (n = 0; n < 22; n++) {
        float rx = 72.0f + pv_hash(n * 7) * 96.0f;
        float ry = 12.0f - (rx - 120.0f) * 0.03f;
        float ang = -1.5707963f + (pv_hash(n * 13) - 0.5f) * 2.5f;
        float len = 14.0f + pv_hash(n * 19) * 22.0f;
        uint16_t nc = (n % 3 == 0) ? PV_G : ((n & 1) ? PV_GF : PV_GD);
        pv_linef(rx, ry, rx + pv_cos(ang) * len, ry + pv_sin(ang) * len, nc);
    }

    /* 7 rows of pure-black solid-occlusion wireframe Fibonacci scales */
    for (r = 0; r < 7; r++) {
        float u = (float)r * (1.0f / 6.0f);
        float tilt = pv_sin(u * 2.4f) * 3.5f;
        float y = 24.0f + (float)r * 15.2f;
        float width = pv_sin(pv_pow(u, 0.72f) * (FM_PI * 0.92f) + 0.18f) * 53.0f;
        int cols = (int)pv_irnd(width * (1.0f / 10.5f));
        if (cols < 2) cols = 2;
        for (j = 0; j < cols; j++) {
            float ju = cols == 1 ? 0.0f : ((float)j / (float)(cols - 1)) * 2.0f - 1.0f;
            float x = cx + tilt + ju * (width - 7.0f) + (pv_hash(r * 23 + j * 11) - 0.5f) * 3.2f;
            int stage = r * 5 + j;
            float stp = is_sh ? pv_floor(t * freq * 0.6f) : (t * freq);
            float mod = is_sh ? (pv_hash(stage * 31 + (int32_t)stp * 7) * 2.0f - 1.0f)
                              : pv_sin(stp - (float)r * 0.65f + ju * 2.1f);
            float lift = mod * idx * (2.2f + hit * 2.8f);
            int32_t ix = pv_irnd(x), iy = pv_irnd(y + lift), sy;
            uint16_t rim = (j == 0 || j == cols - 1) ? SAP_BK_HI : SAP_BK_MD;

            /* Pure-black solid occlusion diamond + warm-wood wireframe edges & keel */
            for (sy = -6; sy <= 9; sy++) {
                int32_t hw = sy <= 2 ? (9 * (sy + 6)) / 8 : (9 * (9 - sy)) / 7;
                if (hw > 0) pv_rect(ix - hw, iy + sy, hw * 2 + 1, 1, PV_BG);
            }
            pv_line(ix, iy - 6, ix + 9, iy + 2, rim);
            pv_line(ix + 9, iy + 2, ix, iy + 9, rim);
            pv_line(ix, iy + 9, ix - 9, iy + 2, rim);
            pv_line(ix - 9, iy + 2, ix, iy - 6, rim);
            pv_line(ix, iy - 4, ix, iy + 8, SAP_BK_LO);
            pv_line(ix - 4, iy + 6, ix + 4, iy + 6, (r & 1) ? SAP_BK_HI : SAP_BK_MD);

            if (ndrips < 10 && (
                (r == 1 && j == cols - 1) || (r == 2 && j == 0) ||
                (r == 3 && j == (cols * 2) / 3) || (r == 4 && (j == 0 || j == cols - 1)) ||
                (r == 5 && j == cols / 3) || (r == 6 && (j == 0 || j == cols - 1)))) {
                dx_a[ndrips] = (int16_t)ix;
                dy_a[ndrips] = (int16_t)(iy + 8);
                dside[ndrips] = ju;
                dseed[ndrips] = r * 19 + j * 13;
                dbot[ndrips] = (uint8_t)(r >= 5);
                ndrips++;
            }
        }
    }

    /* Irregular contour-hugging viscous sap drips oozing out from between the scales */
    {
        float fspd = 0.24f + k0 * 0.50f;
        for (i = 0; i < ndrips; i++) {
            float cyc = pv_frac(t * (fspd * (0.7f + pv_hash(dseed[i]) * 0.65f)) + pv_hash(dseed[i] + 5));
            float wob = pv_sin(t * (3.0f + k0 * 9.0f) + (float)dseed[i]) * idx * (1.3f + hit * 2.2f);
            float max_l = (dbot[i] ? 24.0f : 18.0f) + pv_hash(dseed[i] + 9) * 18.0f + idx * 10.0f;
            int thk = (pv_hash(dseed[i] + 11) > 0.55f) ? 2 : 1;
            if (cyc < 0.74f) {
                float st = cyc * (1.0f / 0.74f);
                float len = 4.0f + st * max_l;
                int s;
                int32_t lx = dx_a[i], ly = dy_a[i];
                for (s = 1; s <= 6; s++) {
                    float su = (float)s * (1.0f / 6.0f);
                    float belly = pv_sin(su * FM_PI) * dside[i] * (dbot[i] ? 2.5f : 5.5f);
                    int32_t nx = pv_irnd((float)dx_a[i] + belly + wob * su);
                    int32_t ny = pv_irnd((float)dy_a[i] + su * len);
                    sapv_line2(lx + 1, ly + 1, nx + 1, ny + 1, PV_YD, thk);
                    sapv_line2(lx, ly, nx, ny, (i % 3 == 0) ? SAP_YM : PV_Y, thk);
                    lx = nx; ly = ny;
                }
                {
                    int32_t br = (int32_t)pv_floor(1.6f + st * 1.8f + hit * 0.7f);
                    sapv_ellip(lx, ly + 1, br, br + 1, PV_Y);
                    pv_pset(lx - 1, ly - 1, (i == 2) ? PV_G : PV_W_C);
                }
            } else {
                float fall = (cyc - 0.74f) * (1.0f / 0.26f);
                int32_t fy = pv_irnd((float)dy_a[i] + max_l + fall * fall * (float)(PV_H - dy_a[i] + 8));
                int32_t fx = pv_irnd((float)dx_a[i] + dside[i] * 2.0f + wob * 0.4f);
                sapv_ellip(dx_a[i], dy_a[i] + 1, 2, 2, PV_YD);
                pv_pset(dx_a[i], dy_a[i], PV_Y);
                if (fy < PV_H + 4) {
                    sapv_ellip(fx, fy, 2, 3, PV_Y);
                    pv_pset(fx - 1, fy - 1, (i % 3 == 0) ? PV_G : PV_W_C);
                }
            }
        }
    }
}

/* 3 SLICE (4B): Gnarled fluted stump + live Core-2 Lorenz wood veins + furrow-locked sap rivers */
static SAPV_ATTR void sapv_slice_rim(float th, float *rx, float *ry)
{
    float lob = 1.0f + 0.085f * pv_sin(th * 3.0f + 0.5f)
              + 0.055f * pv_cos(th * 5.0f - 0.8f)
              + 0.030f * pv_sin(th * 9.0f + 1.2f);
    *rx = 120.0f + pv_cos(th) * 80.0f * lob;
    *ry = 54.0f + pv_sin(th) * 32.0f * lob;
}

static SAPV_ATTR void sapv_slice_wall(float th, float v, float *wx, float *wy)
{
    float rx, ry, flare, flute, bump;
    sapv_slice_rim(th, &rx, &ry);
    flare = v * pv_sqrt(v) * 24.0f * pv_cos(th);
    flute = pv_sin(th * 6.0f + v * 2.2f) * 3.5f * v;
    bump = (sapv_noise1(v * 4.5f + th * 3.0f, 73) - 0.5f) * 4.5f * v;
    *wx = rx + flare + flute + bump;
    *wy = ry + v * ((float)PV_H - ry + 6.0f);
}

static SAPV_ATTR void sapv_draw_slice(const sap_state_t *sap, float t, float k0, float k1, float k2, float k3, float hit)
{
    int s, b, sc, a, i;
    float starve = k2;
    int32_t q = starve > 0.35f ? (int32_t)pv_irnd((starve - 0.25f) * 4.0f) : 1;
    if (q < 1) q = 1;

    /* 1. Deep vertical bark furrows, weathered ridges, horizontal checks & left-flank knot (pure wireframe) */
    for (b = 0; b <= 20; b++) {
        float th = 0.06f + (float)b * ((FM_PI - 0.12f) / 20.0f);
        int is_r = ((b & 1) == 0);
        uint16_t fcol = (b == 0 || b == 20) ? SAP_BK_HI : (is_r ? SAP_BK_MD : SAP_BK_LO);
        int32_t lx = 0, ly = 0;
        for (s = 0; s <= 12; s++) {
            float wx, wy;
            int32_t nx, ny;
            sapv_slice_wall(th, (float)s * (1.0f / 12.0f), &wx, &wy);
            nx = pv_irnd(wx); ny = pv_irnd(wy);
            if (s > 0) pv_line(lx, ly, nx, ny, fcol);
            lx = nx; ly = ny;
        }
    }
    for (sc = 0; sc < 12; sc++) {
        float th = 0.25f + pv_hash(sc * 17) * (FM_PI - 0.5f);
        float v = 0.2f + pv_hash(sc * 29) * 0.72f;
        float wx, wy;
        sapv_slice_wall(th, v, &wx, &wy);
        pv_line(pv_irnd(wx) - 4, pv_irnd(wy), pv_irnd(wx) + 4, pv_irnd(wy) + 1, SAP_BK_LO);
    }
    {
        float kx, ky;
        sapv_slice_wall(2.22f, 0.48f, &kx, &ky);
        sapv_ellip(pv_irnd(kx), pv_irnd(ky), 6, 4, PV_BG);
        sapv_ring(kx, ky, 6.5f, 5.0f, 16, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, SAP_BK_HI, 1);
        sapv_ring(kx, ky, 3.2f, 2.4f, 12, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, SAP_BK_LO, 1);
    }

    /* 2. Pure-black solid-occlusion saw-cut wood top + double warm-wood wireframe rim */
    {
        int32_t y;
        for (y = 18; y <= 90; y++) {
            float dy = (float)(y - 54) * (1.0f / 34.0f);
            if (fm_fabsf(dy) >= 0.99f) continue;
            {
                float c0 = pv_sqrt(1.0f - dy * dy);
                float th1 = (dy >= 0.0f) ? (1.5707963f - c0 * 1.5707963f) : (-1.5707963f + c0 * 1.5707963f);
                float th2 = FM_PI - th1;
                float rx1, ry1, rx2, ry2;
                int32_t xL, xR;
                sapv_slice_rim(th1, &rx1, &ry1);
                sapv_slice_rim(th2, &rx2, &ry2);
                xL = pv_irnd(rx2); xR = pv_irnd(rx1);
                if (xR > xL) pv_rect(xL, y, xR - xL, 1, PV_BG);
            }
        }
        /* Crisp gnarled outer bark rim + inner cambium wire + faint saw-tooth scratches */
        {
            int32_t lx = 0, ly = 0, ilx = 0, ily = 0;
            for (a = 0; a <= 56; a++) {
                float rx, ry;
                int32_t nx, ny, inx, iny;
                sapv_slice_rim((float)a * (FM_TWO_PI / 56.0f), &rx, &ry);
                nx = pv_irnd(rx); ny = pv_irnd(ry);
                inx = pv_irnd(120.0f + (rx - 120.0f) * 0.90f);
                iny = pv_irnd(54.0f + (ry - 54.0f) * 0.90f);
                if (a > 0) {
                    pv_line(lx, ly, nx, ny, SAP_BK_HI);
                    pv_line(ilx, ily, inx, iny, SAP_BK_MD);
                }
                lx = nx; ly = ny; ilx = inx; ily = iny;
            }
        }
        for (s = 0; s < 5; s++)
            pv_line(68 + s * 6, 38 + s * 7, 168 - s * 5, 40 + s * 7, SAP_BK_LO);
    }

    /* 4. LIVE 256-pt 3D Lorenz Attractor from Core 2 DSP = the living wood-grain veins! */
    if (sap) {
        float sx = 2.55f + k1 * 0.50f;
        float sy = 0.72f + k1 * 0.14f;
        uint16_t head = sap->lor_head;
        int32_t lx = 0, ly = 0;
        for (i = 0; i < (int)SAP_LOR_LEN; i++) {
            uint16_t idx = (uint16_t)((head + (uint16_t)i) & SAP_LOR_MASK);
            float fx = (float)sap->lor_x[idx] * 0.25f;
            float fz = (float)sap->lor_z[idx] * 0.25f + 25.0f;
            int32_t nx = (pv_irnd(120.0f + fx * sx) / q) * q;
            int32_t ny = (pv_irnd(71.0f - fz * sy) / q) * q;
            if (i > 0) {
                float u = (float)i * (1.0f / (float)SAP_LOR_LEN);
                uint16_t col = u > 0.90f ? PV_W_C : (u > 0.66f ? PV_Y : (u > 0.36f ? SAP_YM : (u > 0.14f ? PV_YD : PV_YF)));
                pv_line(lx, ly, nx, ny, col);
            }
            lx = nx; ly = ny;
        }
        sapv_ellip(lx, ly, 2, 2, PV_G);
    }

    /* 5. Sap rivers locked directly inside irregular bark furrows (non-elastic, monotonic downward flow;
     * amount & furrow reach scale smoothly with SPUTTR k3, independent of CHAOS k0!) */
    {
        /* Balanced center-out emergence order so sap bleeds symmetrically across the stump as SPUTTR rises */
        static const uint8_t RV_B[8]   = {10, 4, 16, 8, 14, 2, 18, 11};
        static const float   RV_SPD[8] = {0.24f, 0.21f, 0.13f, 0.12f, 0.19f, 0.14f, 0.18f, 0.16f};
        static const float   RV_LEN[8] = {1.00f, 0.96f, 0.70f, 0.64f, 0.92f, 0.76f, 0.84f, 0.54f};
        static const float   RV_PH[8]  = {0.22f, 0.53f, 0.44f, 0.81f, 0.09f, 0.12f, 0.88f, 0.64f};
        static const uint8_t RV_THK[8] = {2, 2, 1, 1, 2, 1, 2, 1};
        float sap_lvl = k3 * 8.0f;
        int16_t bedx[13], bedy[13];
        (void)k0;
        for (i = 0; i < 8; i++) {
            float amt = fm_clampf(sap_lvl - (float)i, 0.0f, 1.0f);
            float th, rx, ry, rlen;
            int sput_dim;
            if (amt <= 0.02f) continue;
            th = 0.06f + (float)RV_B[i] * ((FM_PI - 0.12f) / 20.0f);
            rlen = RV_LEN[i] * (0.18f + 0.82f * amt);
            sput_dim = (k3 > 0.45f && pv_hash(i * 19 + (int32_t)(t * 7.0f)) > (0.94f - k3 * 0.16f));
            sapv_slice_rim(th, &rx, &ry);
            bedx[0] = (int16_t)pv_irnd(120.0f + (rx - 120.0f) * 0.91f);
            bedy[0] = (int16_t)pv_irnd(54.0f + (ry - 54.0f) * 0.91f);
            for (s = 0; s < 12; s++) {
                float wx, wy;
                sapv_slice_wall(th, ((float)s * (1.0f / 11.0f)) * rlen, &wx, &wy);
                bedx[s + 1] = (int16_t)pv_irnd(wx);
                bedy[s + 1] = (int16_t)pv_irnd(wy);
            }
            sapv_ellip(pv_irnd(rx), pv_irnd(ry), (int32_t)RV_THK[i] + (amt > 0.5f ? 1 : 0), 2, PV_Y);
            sapv_draw_river(bedx, bedy, 13, (int)RV_THK[i], t, RV_SPD[i], RV_PH[i], hit, sput_dim, i == 0);
        }
    }

    /* Clock-starve aliasing dust flecks */
    {
        int nsp = (int)(starve * 20.0f), fseed = (int)(t * 16.0f);
        for (i = 0; i < nsp; i++)
            pv_pset(42 + (int)(pv_hash(i * 11 + fseed) * 156.0f),
                    30 + (int)(pv_hash(i * 17 + fseed) * 84.0f), PV_W_C);
    }
}

/* 4 BURL (5B): Pure-black wireframe tree burl framing an endless barberpole amber drain + dripping hollow eye */
static SAPV_ATTR void sapv_burl_eye(float th, float *ex, float *ey)
{
    float crag = 1.0f + 0.14f * pv_sin(th * 3.0f - 0.6f) + 0.09f * pv_cos(th * 5.0f + 0.4f);
    *ex = 120.0f + pv_cos(th) * 21.0f * crag;
    *ey = 77.0f + pv_sin(th) * 15.0f * crag;
}

static SAPV_ATTR void sapv_draw_burl(const sap_state_t *sap, float t, float k0, float k1, float k2, float k3, float hit)
{
    static float s_bt = -1.0f, s_rad = 0.0f, s_rot = 0.0f;
    const float cx = 120.0f, cy = 77.0f;
    float spin_s = (k0 - 0.5f) * 2.0f;
    float aspin = fm_fabsf(spin_s);
    float spin_v = aspin < 0.03f ? 0.0f : (spin_s * (0.10f + 0.90f * aspin));
    float vort = (k1 - 0.5f) * 2.0f;
    float avort = fm_fabsf(vort);
    float fold_u = k2 < 0.5f ? (k2 * 2.0f) : 1.0f;
    float xrm_u = k2 > 0.5f ? ((k2 - 0.5f) * 2.0f) : 0.0f;
    float whip_u = (k3 - 0.5f) * 2.0f;
    float awhip = fm_fabsf(whip_u);
    float whip_live = sap ? sap->a_r : (whip_u * hit);
    float awl = fm_fabsf(whip_live);
    float dt = t - s_bt;
    int n_rings = 3 + (int)(avort * 6.0f + 0.5f);
    float inv_n = 1.0f / (float)n_rings;
    float rad_flare = 1.0f + fm_clampf(whip_live * 0.16f, -0.22f, 0.26f);
    int r, m, i;

    if (dt < 0.0f || dt > 0.5f) dt = 0.0f;
    s_bt = t;
    /* Smoothly integrated radial drain & angular spin: 0 at SPIN=0 Hz, fast swirl at +/-90 Hz, plus live WHIP surge */
    s_rad = pv_frac(s_rad + dt * (spin_v * 0.52f + whip_live * 0.28f));
    s_rot += dt * (spin_v * 4.2f + whip_live * 3.8f);
    if (s_rot > FM_TWO_PI) s_rot -= FM_TWO_PI;
    if (s_rot < -FM_TWO_PI) s_rot += FM_TWO_PI;

    /* 1. Gnarled outer tree-burl bark grain wires & checks around basin (pure black background) */
    for (r = 10; r >= 6; r--) {
        float rad = (float)r * 14.0f;
        sapv_ring(cx, cy, rad * 1.18f, rad * 0.82f, 44,
                  0.14f, 3.0f, (float)r, 0.08f, 6.0f, -(float)r * 0.7f, 0.0f,
                  (r & 1) ? SAP_BK_LO : SAP_BK_MD, 1);
    }
    for (m = 0; m < 14; m++) {
        float ang = (float)m * 0.45f + 0.1f;
        float dist = 78.0f + pv_hash(m * 13) * 42.0f;
        float ca = pv_cos(ang), sa = pv_sin(ang);
        int32_t mx = pv_irnd(cx + ca * dist * 1.25f);
        int32_t my = pv_irnd(cy + sa * dist * 0.85f);
        pv_line(mx, my, mx + pv_irnd(-sa * 14.0f), my + pv_irnd(ca * 10.0f), SAP_BK_LO);
    }

    /* Recessed pure-black basin inside the knotted burl + warm-wood wireframe rim */
    sapv_ellip(120, 77, 94, 63, PV_BG);
    sapv_ring(cx, cy, 95.0f, 64.0f, 48, 0.10f, 4.0f, 0.7f, 0.06f, 7.0f, 0.0f, 0.0f, SAP_BK_HI, 1);

    /* 2. Unified whirlpool rings: SPIN (K1) drives smooth speed/dir, VORTEX (K2) drives ring count/twist/polarity,
     * MORPH (K3) morphs FOLD pleats -> counter-rotating 7-lobe X-RM rings, WHIP (K4) adds live lash halo & flare */
    for (r = 0; r <= n_rings; r++) {
        int is_whip = (r == n_rings);
        int is_xrm = (!is_whip && xrm_u > 0.05f && (r % 3) == 2);
        float u = pv_frac((float)r * inv_n + (is_xrm ? -s_rad * 1.15f : s_rad));
        float rad = (15.0f + u * u * 75.0f) * rad_flare;
        float a1, f1, p1, a2, f2, p2, rot;
        uint16_t col;
        int thk = 1;
        if (is_whip) {
            if (awhip <= 0.05f) break;
            rad = (28.0f + awhip * 36.0f + awl * 20.0f) * rad_flare;
            a1 = 0.16f + awhip * 0.16f + awl * 0.14f;
            f1 = 2.0f; p1 = s_rot * (whip_u >= 0.0f ? 1.8f : -1.8f);
            a2 = 0.10f * awhip; f2 = 3.0f; p2 = -p1;
            rot = p1 * 0.5f;
            col = awl > 0.40f ? PV_W_C : (whip_u >= 0.0f ? PV_Y : PV_G);
            thk = 2;
        } else if (is_xrm) {
            a1 = 0.09f + xrm_u * 0.16f; f1 = 7.0f; p1 = -s_rot * 1.6f;
            a2 = 0.08f * xrm_u; f2 = 4.0f; p2 = s_rot;
            rot = -s_rot * 0.85f;
            col = (xrm_u > 0.55f && u < 0.45f) ? PV_W_C : PV_G;
        } else {
            a1 = 0.07f + avort * 0.06f; f1 = 3.0f; p1 = 0.4f + s_rot;
            a2 = 0.03f + fold_u * 0.28f; f2 = 5.0f; p2 = -s_rot * 1.35f;
            rot = u * vort * 4.2f + s_rot * 0.55f;
            col = (vort >= -0.05f)
                ? (u < 0.25f ? PV_G : (u < 0.65f ? PV_Y : PV_YD))
                : (u < 0.22f ? PV_W_C : (u < 0.58f ? PV_G : SAP_YM));
            if (u > 0.45f && u < 0.78f) thk = 2;
        }
        if (rad > 91.0f) rad = 91.0f;
        sapv_ring(cx, cy, rad * 1.20f, rad * 0.77f, 38, a1, f1, p1, a2, f2, p2, rot, col, thk);
    }

    /* 3. Irregular bark-lipped central hollow eye (pure wireframe) */
    sapv_ellip(120, 77, 20, 14, PV_BG);
    sapv_ring(cx, cy, 21.0f, 15.0f, 32, 0.14f, 3.0f, -0.6f, 0.09f, 5.0f, 0.4f, 0.0f, SAP_BK_HI, 1);
    sapv_ring(cx, cy, 19.0f, 13.5f, 32, 0.14f, 3.0f, -0.6f, 0.09f, 5.0f, 0.4f, 0.0f, SAP_BK_MD, 1);

    /* 4. 4 uneven sap drips oozing off the jagged upper hollow lip into the drain */
    {
        static const float E_TH[4]  = {-2.18f, -1.62f, -1.12f, -0.72f};
        static const float E_MUL[4] = {0.78f,   1.00f,  0.66f,  0.88f};
        static const float E_LEN[4] = {13.0f,  18.0f,  14.0f,  11.0f};
        static const float E_PH[4]  = {0.18f,   0.02f,  0.57f,  0.33f};
        for (i = 0; i < 4; i++) {
            float lx, ly, cyc, sway;
            sapv_burl_eye(E_TH[i], &lx, &ly);
            sapv_ellip(pv_irnd(lx), pv_irnd(ly) + 1, 3, 2, PV_YD);
            pv_rect(pv_irnd(lx), pv_irnd(ly), 2, 2, PV_Y);
            cyc = pv_frac(t * 0.48f * E_MUL[i] + E_PH[i]);
            sway = pv_sin(t * 5.0f + (float)i * 2.0f) * fold_u * 2.2f;
            if (cyc < 0.68f) {
                float st = cyc * (1.0f / 0.68f);
                float len = 2.0f + st * E_LEN[i];
                int32_t x0 = pv_irnd(lx), y0 = pv_irnd(ly) + 1;
                int32_t x1 = pv_irnd(lx + sway), y1 = pv_irnd(ly + len);
                int32_t br = (int32_t)pv_floor(1.3f + st * 1.7f + hit * 0.7f);
                sapv_line2(x0 + 1, y0, x1 + 1, y1, PV_YD, i == 1 ? 2 : 1);
                sapv_line2(x0, y0, x1, y1, i == 1 ? PV_Y : SAP_YM, i == 1 ? 2 : 1);
                sapv_ellip(x1, y1 + 1, br, br + 1, PV_Y);
                pv_pset(x1 - 1, y1 - 1, i == 1 ? PV_W_C : PV_G);
            } else {
                float fall = (cyc - 0.68f) * (1.0f / 0.32f);
                int32_t fx = pv_irnd(lx + sway * 0.5f);
                int32_t fy = pv_irnd(ly + E_LEN[i] + fall * 11.0f);
                if (fy < (int32_t)cy + 12) {
                    sapv_ellip(fx, fy, 2, 3, PV_Y);
                    pv_pset(fx - 1, fy - 1, PV_W_C);
                } else {
                    pv_pset(fx - 2, (int32_t)cy + 9, PV_G);
                    pv_pset(fx + 2, (int32_t)cy + 10, PV_W_C);
                }
            }
        }
    }
}

static SAPV_ATTR void draw_sap_viz(uint8_t mode, const sap_state_t *sap, float t,
                                   float k0, float k1, float k2, float k3, float hit)
{
    switch (mode) {
    case SAP_LATEX: sapv_draw_latex(t, k0, k1, k2, hit); break;
    case SAP_WOUND: sapv_draw_wound(t, k0, k1, k2, k3, hit); break;
    case SAP_CONE:  sapv_draw_cone(t, k0, k1, k2, k3, hit); break;
    case SAP_SLICE: sapv_draw_slice(sap, t, k0, k1, k2, k3, hit); break;
    default:        sapv_draw_burl(sap, t, k0, k1, k2, k3, hit); break;
    }
}
