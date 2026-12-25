/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project
 * Verbatim Crescent Rings & FX visualizations (Reverb, Beady, Ping Pong, Tape Delay,
 * Cloudy Stretch, Cloudy Loop) palette-mapped strictly to Flare Orange + Solar Yellow. */
#pragma once

#define FX_VIZ_X0 8
#define FX_VIZ_X1 232
#define FX_VIZ_Y0 26
#define FX_VIZ_Y1 174
#define FX_VS ((float)(FX_VIZ_Y1 - FX_VIZ_Y0) / 84.0f)

/* Native Flare right-viewport transform (uniform 1:1 aspect ratio into x=[64..234], y=[46..152]) */
#define FXV_VP_X0   64.0f
#define FXV_VP_CY   99.0f
#define FXV_VP_S    (170.0f / 240.0f)
#define FXV_VP_XMIN 62
#define FXV_VP_XMAX 238
#define FXV_VP_YMIN 27
#define FXV_VP_YMAX 168

static inline float fxv_txf(float x) { return FXV_VP_X0 + x * FXV_VP_S; }
static inline float fxv_tyf(float y) { return FXV_VP_CY + (y - 100.0f) * FXV_VP_S; }

static APP_MINSIZE __attribute__((noinline)) void fxv_pset(int32_t x, int32_t y, uint16_t c)
{
    int32_t sx = pv_irnd(fxv_txf((float)x));
    int32_t sy = pv_irnd(fxv_tyf((float)y));
    if (sx >= FXV_VP_XMIN && sx < FXV_VP_XMAX && sy >= FXV_VP_YMIN && sy < FXV_VP_YMAX)
        cv_pset(sx, sy, c);
}

static APP_MINSIZE __attribute__((noinline)) void fxv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    if (w <= 0 || h <= 0) return;
    int32_t sx0 = pv_irnd(fxv_txf((float)x));
    int32_t sx1 = pv_irnd(fxv_txf((float)(x + w)));
    int32_t sy0 = pv_irnd(fxv_tyf((float)y));
    int32_t sy1 = pv_irnd(fxv_tyf((float)(y + h)));
    if (sx1 <= sx0) sx1 = sx0 + 1;
    if (sy1 <= sy0) sy1 = sy0 + 1;
    if (sx0 < FXV_VP_XMIN) sx0 = FXV_VP_XMIN;
    if (sx1 > FXV_VP_XMAX) sx1 = FXV_VP_XMAX;
    if (sy0 < FXV_VP_YMIN) sy0 = FXV_VP_YMIN;
    if (sy1 > FXV_VP_YMAX) sy1 = FXV_VP_YMAX;
    if (sx1 > sx0 && sy1 > sy0) cv_rect(sx0, sy0, sx1 - sx0, sy1 - sy0, c);
}

static APP_MINSIZE __attribute__((noinline)) void fxv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    float fx0 = fxv_txf((float)x0), fy0 = fxv_tyf((float)y0);
    float fx1 = fxv_txf((float)x1), fy1 = fxv_tyf((float)y1);
    if (c != C_BLACK && x0 != x1 && y0 != y1) {
        cv_line_aa_clip(fx0, fy0, fx1, fy1, c, 1, FXV_VP_YMIN, FXV_VP_YMAX);
        return;
    }
    {
        int32_t sx0 = pv_irnd(fx0), sy0 = pv_irnd(fy0), sx1 = pv_irnd(fx1), sy1 = pv_irnd(fy1);
        int32_t dx = sx1 > sx0 ? sx1 - sx0 : sx0 - sx1;
        int32_t dy = sy1 > sy0 ? sy1 - sy0 : sy0 - sy1;
        int32_t sx = sx0 < sx1 ? 1 : -1;
        int32_t sy = sy0 < sy1 ? 1 : -1;
        int32_t err = dx - dy;
        for (;;) {
            if (sx0 >= FXV_VP_XMIN && sx0 < FXV_VP_XMAX && sy0 >= FXV_VP_YMIN && sy0 < FXV_VP_YMAX)
                cv_pset(sx0, sy0, c);
            if (sx0 == sx1 && sy0 == sy1) break;
            {
                int32_t e2 = err * 2;
                if (e2 > -dy) { err -= dy; sx0 += sx; }
                if (e2 < dx)  { err += dx; sy0 += sy; }
            }
        }
    }
}

static APP_MINSIZE __attribute__((noinline)) void fxv_outline(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    if (w <= 0 || h <= 0) return;
    int32_t sx0 = pv_irnd(fxv_txf((float)x));
    int32_t sx1 = pv_irnd(fxv_txf((float)(x + w))) - 1;
    int32_t sy0 = pv_irnd(fxv_tyf((float)y));
    int32_t sy1 = pv_irnd(fxv_tyf((float)(y + h))) - 1;
    if (sx1 < sx0) sx1 = sx0;
    if (sy1 < sy0) sy1 = sy0;
    outline(sx0, sy0, sx1 - sx0 + 1, sy1 - sy0 + 1, c);
}

static void fx_pset(int32_t x, int32_t y, uint16_t c)
{
    if (x >= FX_VIZ_X0 && x <= FX_VIZ_X1 && y >= FX_VIZ_Y0 && y <= FX_VIZ_Y1)
        fxv_pset(x, y, c);
}

static uint32_t fx_hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

static __attribute__((noinline)) float fx_hashf(uint32_t x)
{
    return (float)(fx_hash(x) & 0xFFFFu) * (1.0f / 65536.0f);
}

/* Sum of two uniform hashes -> smooth triangular bell in [-1, 1] for soft cloud motes */
static __attribute__((noinline)) float fx_bellf(uint32_t x)
{
    uint32_t h = fx_hash(x);
    float a = (float)(h & 0xFFFu) * (1.0f / 4096.0f);
    float b = (float)((h >> 12) & 0xFFFu) * (1.0f / 4096.0f);
    return a + b - 1.0f;
}

/* Chunky 3D-shaded circular bead (r = 2..5 px) with bottom-right shadow and specular highlight */
static __attribute__((noinline)) void fx_draw_3d_bead(int32_t cx, int32_t cy, int32_t r, uint16_t body, uint16_t shadow, int hi)
{
    int32_t dx, dy, r2 = r * r + (r >= 4 ? 2 : (r >= 3 ? 1 : 0));
    for (dy = -r; dy <= r; dy++)
        for (dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r2) {
                uint16_t col = (dx + dy >= (r * 3) / 4) ? shadow : body;
                fx_pset(cx + dx, cy + dy, col);
            }
    if (hi && r >= 2) {
        int32_t hx = cx - (r >= 4 ? 2 : 1), hy = cy - (r >= 4 ? 2 : 1);
        fx_pset(hx, hy, CR_WHITE);
        if (r >= 4) { fx_pset(hx + 1, hy, CR_WHITE); fx_pset(hx, hy + 1, CR_WHITE); }
    }
}

static __attribute__((noinline)) void fx_draw_ring_bead(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    int32_t i, steps = r < 2 ? 8 : r * 8;
    for (i = 0; i < steps; i++) {
        float a = FM_TWO_PI * (float)i / (float)steps;
        fx_pset(cx + pv_irnd((float)r * fm_cosf(a)),
                cy + pv_irnd((float)r * fm_sinf(a)), c);
    }
}

/* FX animation phase integrators (advances only while audio is present, matching Crescent) */
static float fx_in_phase[2];
static float fx_wet_phase[2];
static uint32_t fx_anim_ms;

static void fx_viz_tick_phases(void)
{
    uint32_t now = plat_ms();
    float dt = fx_anim_ms ? (float)(now - fx_anim_ms) * 0.001f : (1.0f / 30.0f);
    fx_anim_ms = now;
    if (dt > 0.25f) dt = 0.25f;
    if (glo.visuals) return;
    if (g_fviz.fx1_env_in > 0.002f) {
        fx_in_phase[0] += dt;
        if (fx_in_phase[0] > 10000.0f) fx_in_phase[0] -= 10000.0f;
    }
    if (g_fviz.fx1_env > 0.002f) {
        fx_wet_phase[0] += dt;
        if (fx_wet_phase[0] > 10000.0f) fx_wet_phase[0] -= 10000.0f;
    }
    if (g_fviz.fx2_env_in > 0.002f) {
        fx_in_phase[1] += dt;
        if (fx_in_phase[1] > 10000.0f) fx_in_phase[1] -= 10000.0f;
    }
    if (g_fviz.fx2_env > 0.002f) {
        fx_wet_phase[1] += dt;
        if (fx_wet_phase[1] > 10000.0f) fx_wet_phase[1] -= 10000.0f;
    }
}

/* =================================================== RINGS (VERBATIM CRESCENT) === */
static APP_MINSIZE __attribute__((noinline)) void draw_rings_viz(uint8_t rm, float st, float br, float dp, float tn, float env, int live, float phase, int orb_slot)
{
    const int32_t x0 = FX_VIZ_X0 + 8, x1 = FX_VIZ_X1 - 8;
    const int32_t cx = 120, cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2;
    int32_t i, s;

    if (rm >= N_RINGS_MODEL) rm = RINGS_MODEL_MODAL;

    if (rm == RINGS_MODEL_SYMPATHETIC || rm == RINGS_MODEL_STRING) {
        int n_str = (rm == RINGS_MODEL_SYMPATHETIC) ? 6 : (orb_slot == 2 ? 1 : 2);
        int32_t span_y = (n_str == 6) ? 76 : (n_str == 2 ? 32 : 0);
        int32_t y_top = (rm == RINGS_MODEL_SYMPATHETIC ? cy + 8 : cy) - span_y / 2;
        int32_t inset = (int32_t)fm_floorf(tn * 46.0f + 0.5f);
        int32_t bx0 = x0 + inset, bx1 = x1 - inset, bw = bx1 - bx0;
        float mute = 1.0f - dp;
        int32_t pad_w = mute > 0.04f ? (int32_t)fm_floorf(6.0f + mute * mute * ((float)bw * 0.25f) + 0.5f) : 0;
        int32_t rail_pad = (n_str == 6) ? 8 : 16;
        if (pad_w > (bw - 20) / 2) pad_w = (bw - 20) / 2;
        if (pad_w < 0) pad_w = 0;

        /* Smoked Copper acoustic soundbox casing (pure-black interior + dim ember rails + Flare rosette) */
        {
            const uint16_t COL_CASE_FILL = RGB(22, 10, 2);
            const uint16_t COL_CASE_GRN  = RGB(28, 12, 2);
            const uint16_t COL_CASE_SHD  = RGB(36, 16, 2);
            const uint16_t COL_CASE_HI   = RGB(164, 72, 10);
            const uint16_t COL_ROS_DARK  = RGB(30, 14, 2);
            const uint16_t COL_FELT_BG   = RGB(24, 14, 6);
            const uint16_t COL_FELT_HI   = RGB(84, 44, 16);
            const uint16_t COL_FELT_RIM  = RGB(144, 78, 28);
            int32_t box_x0 = x0 - 4, box_x1 = x1 + 4, bw_box = box_x1 - box_x0 + 1;
            int32_t box_y0 = y_top - rail_pad - 4, box_y1 = y_top + span_y + rail_pad + 4, bh_box = box_y1 - box_y0 + 1;
            int32_t in_y0 = box_y0 + 5, in_y1 = box_y1 - 5;
            int32_t y_mid = (in_y0 + in_y1) / 2;
            int32_t hole_r = (n_str == 6) ? 19 : 13;
            int32_t ro = hole_r + 3, r0_2 = hole_r * hole_r, r1_2 = (hole_r + 1) * (hole_r + 1);
            int32_t r2_2 = (hole_r + 2) * (hole_r + 2), r3_2 = ro * ro;
            int32_t yy, xx;

            fxv_rect(box_x0, box_y0, bw_box, bh_box, COL_CASE_FILL);
            fxv_rect(box_x0 + 4, in_y0, bw_box - 8, in_y1 - in_y0 + 1, C_BLACK);
            for (yy = in_y0 + 3; yy < in_y1; yy += 5)
                fxv_line(box_x0 + 5, yy, box_x1 - 5, yy, COL_CASE_GRN);

            for (yy = -ro; yy <= ro; yy++) {
                for (xx = -ro; xx <= ro; xx++) {
                    int32_t d2 = xx * xx + yy * yy;
                    if (d2 <= r3_2)
                        fx_pset(cx + xx, y_mid + yy,
                                d2 < r0_2 ? C_BLACK :
                                d2 < r1_2 ? CR_YELLOW :
                                d2 < r2_2 ? COL_ROS_DARK : CR_YELLOW_DIM);
                }
            }

            fxv_line(box_x0 + 1, box_y0 + 1, box_x1 - 1, box_y0 + 1, CR_YELLOW_DIM);
            fxv_line(box_x0 + 1, box_y1 - 3, box_x1 - 1, box_y1 - 3, CR_YELLOW_DIM);
            fxv_line(x0, box_y0 + 3, x1, box_y0 + 3, C_BLACK);
            fxv_line(x0, box_y1 - 2, x1, box_y1 - 2, C_BLACK);
            fxv_outline(box_x0, box_y0, bw_box, bh_box, COL_CASE_HI);
            fxv_line(box_x0, box_y1, box_x1, box_y1, COL_CASE_SHD);
            fxv_line(box_x1, box_y0, box_x1, box_y1, COL_CASE_SHD);
            fxv_outline(box_x0 + 4, in_y0 - 1, bw_box - 8, (in_y1 - in_y0) + 3, CR_YELLOW_DIM);

            if (pad_w > 3) {
                int32_t py0 = in_y0 + 2, py1 = in_y1 - 2, ph = py1 - py0 + 1;
                int32_t side;
                for (side = 0; side < 2; side++) {
                    int32_t px0 = side ? bx1 - pad_w : bx0 + 2;
                    int32_t px1 = side ? bx1 - 2 : bx0 + pad_w;
                    int32_t pw = px1 - px0 + 1;
                    int32_t in_x = side ? px0 : px1;
                    int32_t dir = side ? 1 : -1;
                    int32_t rx0 = px0 + (side ? 2 : 0), rx1 = px1 - (side ? 0 : 2);
                    if (pw < 3) continue;
                    fxv_line(in_x - dir, py0 + 2, in_x - dir, py1 - 1, C_BLACK);
                    fxv_rect(px0, py0 + 2, pw, ph - 4, COL_FELT_BG);
                    fxv_rect(rx0, py0, pw - 2, ph, COL_FELT_BG);
                    for (yy = py0 + 1; yy <= py1 - 1; yy++)
                        for (xx = px0 + 1; xx <= px1 - 1; xx++)
                            if (((xx + yy) % 5) == 0)
                                fx_pset(xx, yy, COL_FELT_HI);
                    fxv_line(rx0, py0, rx1, py0, COL_FELT_RIM);
                    fxv_line(rx0, py1, rx1, py1, COL_FELT_HI);
                    fxv_line(in_x, py0 + 2, in_x, py1 - 2, COL_FELT_RIM);
                    fx_pset(in_x + dir, py0 + 1, COL_FELT_RIM);
                    fx_pset(in_x + dir, py1 - 1, COL_FELT_HI);
                }
            }
        }

        {
            float disp = (rm == RINGS_MODEL_STRING)
                ? (st < 0.24f ? (st - 0.24f) * 4.166f : (st > 0.26f ? (st - 0.26f) * 1.35135f : 0.0f))
                : 0.0f;
            float sag = (disp < -0.04f) ? (-disp * (n_str == 1 ? 7.5f : 4.5f)) : 0.0f;
            int32_t coil_h = (disp > 0.06f) ? (int32_t)(1.5f + disp * (n_str == 1 ? 5.0f : 3.5f)) : 0;
            int32_t coil_mask = disp > 0.60f ? 0 : 1;
        for (s = 0; s < n_str; s++) {
            int32_t sy = y_top + (n_str > 1 ? (s * span_y) / (n_str - 1) : 0);
            float g_f = (n_str == 6)
                ? ((1.0f - br) * 1.4f + ((float)s / 5.0f) * (0.9f - 0.45f * br))
                : ((1.0f - br) * 1.8f);
            int32_t gauge = clampi(1 + (int32_t)(g_f + 0.5f), 1, 3);
            float max_a = (n_str == 6) ? 7.5f : (n_str == 1 ? 13.5f : 10.5f);
            float amp = max_a * env * (0.30f + 0.70f * dp);
            float harm = (n_str == 6)
                ? (1.0f + (float)((s + (int)(st * 4.9f)) % 4))
                : (1.0f + (disp > 0.06f ? (float)(int)(1.0f + disp * 4.2f) : 0.0f));
            float over_mix = (n_str == 6) ? (0.14f + 0.58f * st) : (disp > 0.06f ? (0.35f + 0.62f * disp) : 0.08f);
            int is_hi = (n_str > 1 && (s & 1));
            uint16_t col = live
                ? (is_hi ? CR_GREEN : (env > 0.45f || br > 0.72f ? CR_WHITE : CR_YELLOW))
                : (br > 0.50f ? CR_YELLOW : (br > 0.18f ? CR_YELLOW_DIM : C_GRAY));
            uint16_t col_edge = live
                ? (is_hi ? CR_GREEN_DIM : CR_YELLOW_DIM)
                : (br > 0.50f ? CR_YELLOW_DIM : C_DIM);
            uint16_t col_mid = is_hi ? CR_GREEN_DIM : CR_YELLOW_DIM;
            uint16_t col_faint = is_hi ? RGB(48, 40, 10) : RGB(48, 20, 0);

            {
                int do_blur = (live && amp > 0.55f);
                float osc_a = 0.88f + 0.12f * fm_sinf(phase * (64.0f + (float)s * 7.0f));
                float osc_b = fm_sinf(phase * (53.0f + (float)s * 5.7f) + (float)s * 1.4f);
                float osc_c = fm_cosf(phase * (71.0f + (float)s * 6.3f) + (float)s * 2.1f);
                float core_osc = fm_sinf(phase * (82.0f + (float)s * 9.3f));
                float core_harm = (disp > 0.25f || (n_str == 6 && st > 0.55f)) ? harm : 1.0f;
                int32_t px = bx0, pu1 = sy, pl1 = sy, pm1 = sy, pm2 = sy;
                int16_t core_y[49];
                for (i = 0; i <= 48; i++) {
                    int32_t x = bx0 + (i * bw) / 48;
                    float u = bw > 0 ? (float)(x - bx0) / (float)bw : 0.0f;
                    float win = (i > 0 && i < 48) ? fm_sinf(u * FM_PI) : 0.0f;
                    int32_t base_y = sy + (int32_t)(sag * win + 0.5f);
                    float e = 0.0f, sin_uh = 0.0f;
                    if (sag > 0.6f && (i & 3) == 2) fx_pset(x, sy, C_DIM);
                    if (live && i > 0 && i < 48) {
                        float dist_l = (float)(x - bx0), dist_r = (float)(bx1 - x);
                        float edge_d = dist_l < dist_r ? dist_l : dist_r;
                        float ramp_att = (pad_w > 0 && edge_d < (float)pad_w)
                            ? (0.34f + 0.66f * (edge_d / (float)pad_w)) : 1.0f;
                        sin_uh = fm_sinf(u * harm * FM_PI);
                        e = amp * ramp_att * ((1.0f - over_mix * 0.80f) * win + over_mix * 0.80f * fm_fabsf(sin_uh) * win);
                    }
                    if (do_blur) {
                        int32_t de = (int32_t)(e * osc_a + 0.5f);
                        int32_t u1 = clampi(base_y - de, FX_VIZ_Y0 + 1, FX_VIZ_Y1 - 2);
                        int32_t l1 = clampi(base_y + de, FX_VIZ_Y0 + 1, FX_VIZ_Y1 - 2);
                        int32_t m1 = clampi(base_y + (int32_t)fm_floorf(e * 0.62f * osc_b * (0.55f + 0.45f * sin_uh) + 0.5f),
                                            FX_VIZ_Y0 + 1, FX_VIZ_Y1 - 2);
                        int32_t m2 = clampi(base_y - (int32_t)fm_floorf(
                            e * 0.52f * osc_c * (0.55f + 0.45f * fm_sinf(u * (harm + 1.0f) * FM_PI)) + 0.5f),
                            FX_VIZ_Y0 + 1, FX_VIZ_Y1 - 2);
                        if (i > 0) {
                            fxv_line(px, pu1, x, u1, col_faint);
                            fxv_line(px, pl1, x, l1, col_faint);
                            fxv_line(px, pm1, x, m1, col_mid);
                            fxv_line(px, pm2, x, m2, col_faint);
                        }
                        px = x; pu1 = u1; pl1 = l1; pm1 = m1; pm2 = m2;
                    }
                    {
                        float defl = live ? (e * 0.26f * core_osc * fm_sinf(u * FM_PI * core_harm)) : 0.0f;
                        core_y[i] = (int16_t)clampi(base_y + (int32_t)fm_floorf(defl + 0.5f), FX_VIZ_Y0 + 1, FX_VIZ_Y1 - 2);
                    }
                }
                {
                    int32_t cpx = bx0, cpy = core_y[0];
                    for (i = 1; i <= 48; i++) {
                        int32_t x = bx0 + (i * bw) / 48, y = core_y[i];
                        if (coil_h > 0 && i > 1 && i < 47 && (i & coil_mask) == 0) {
                            int32_t ch = (i & 1) ? coil_h : (coil_h > 2 ? coil_h - 1 : coil_h);
                            fxv_line(x - 1, y - ch, x + 1, y + ch, col_edge);
                            fx_pset(x - 1, y - ch, live ? CR_WHITE : C_GRAY);
                        }
                        if (gauge >= 2) fxv_line(cpx, cpy + 1, x, y + 1, col_edge);
                        if (gauge >= 3) fxv_line(cpx, cpy - 1, x, y - 1, col_edge);
                        fxv_line(cpx, cpy, x, y, col);
                        if (gauge >= 2 && (i & 3) == 0 && !live)
                            fx_pset(x, y, br > 0.35f ? CR_WHITE : C_GRAY);
                        cpx = x; cpy = y;
                    }
                }
            }
        }
        }

        {
            const uint16_t COL_BRG_FILL = RGB(68, 30, 4);
            const uint16_t COL_BRG_DARK = RGB(30, 14, 2);
            int32_t by0 = y_top - rail_pad, bh = span_y + rail_pad * 2 + 1, side;
            for (side = 0; side < 2; side++) {
                int32_t rx = side ? bx1 - 1 : bx0 - 3;
                fxv_rect(rx, by0, 5, bh, COL_BRG_FILL);
                fxv_line(side ? rx + 4 : rx, by0, side ? rx + 4 : rx, by0 + bh - 1, COL_BRG_DARK);
                fxv_line(side ? rx : rx + 4, by0, side ? rx : rx + 4, by0 + bh - 1, CR_WHITE);
            }
            for (s = 0; s < n_str; s++) {
                int32_t sy = y_top + (n_str > 1 ? (s * span_y) / (n_str - 1) : 0);
                uint16_t pin = live ? CR_WHITE : CR_YELLOW;
                fxv_rect(bx0 - 2, sy - 1, 3, 3, pin);
                fxv_rect(bx1, sy - 1, 3, 3, pin);
            }
        }
    } else {
        enum { N_ORB = 6, ORB_SEGS = 48 };
        static const float BASE_R[N_ORB]   = {20.0f, 34.0f, 49.0f, 64.0f, 80.0f, 96.0f};
        static const float TILT_K[N_ORB]   = {0.04f, 0.85f, -0.98f, 0.08f, 0.72f, -0.58f};
        static const float BASE_YAW[N_ORB] = {0.00f, 0.42f, -0.58f, 0.14f, 0.92f, -0.82f};
        static const float ORB_SPD[N_ORB]  = {1.55f, -1.05f, 0.78f, -0.56f, 0.40f, -0.28f};
        static float orb_ph[3];
        static uint32_t orb_ms[3];
        const float cos_cam = 0.9553f;
        const float sin_cam = 0.2955f;
        const float persp_d = 290.0f;
        const float r_scale = 1.18f - 0.66f * tn;
        const int n_active = clampi(2 + (int)fm_floorf(br * 4.0f + 0.45f), 2, N_ORB);
        const float tilt_amp = 0.02f + 1.24f * st + (rm == RINGS_MODEL_FM ? 0.10f * st : 0.0f);
        const float fm_ripple = (rm == RINGS_MODEL_FM) ? (0.040f + 0.060f * env) : (0.012f * env);
        int16_t sx[N_ORB][ORB_SEGS + 1], sy[N_ORB][ORB_SEGS + 1], sz[N_ORB][ORB_SEGS + 1];
        int16_t px_pl[N_ORB], py_pl[N_ORB], pz_pl[N_ORB];
        int16_t tx_pl[N_ORB], ty_pl[N_ORB], tz_pl[N_ORB];
        int pass;
        uint32_t now_ms = plat_ms();
        float dt_s = orb_ms[orb_slot] ? (float)(now_ms - orb_ms[orb_slot]) * 0.001f : 0.0f;
        float t_yaw = glo.visuals ? 0.0f : (float)(now_ms % 120000u) * 0.001f;
        orb_ms[orb_slot] = now_ms;
        if (dt_s > 0.25f) dt_s = 0.25f;
        if (glo.visuals) dt_s = 0.0f;
        orb_ph[orb_slot] += dt_s * (0.18f + 2.40f * dp * dp + (live ? 0.90f * env : 0.0f));
        if (orb_ph[orb_slot] > 600.0f) orb_ph[orb_slot] -= 600.0f;

        {
            const int32_t ocy = cy + 2;
            for (s = 0; s < n_active; s++) {
                float r = BASE_R[s] * r_scale * (1.0f + 0.05f * env);
                float wobble = live ? (0.08f * env * (0.35f + 0.65f * dp) * pv_sin(phase * (4.0f + (float)s * 1.1f))) : 0.0f;
                float inc = TILT_K[s] * tilt_amp + wobble;
                float yaw = BASE_YAW[s] + ((TILT_K[s] > 0.25f || TILT_K[s] < -0.25f) ? t_yaw * (0.12f * ORB_SPD[s]) : 0.0f);
                float ci = pv_cos(inc), si = pv_sin(inc);
                float cyaw = pv_cos(yaw), syaw = pv_sin(yaw);
                float pl_a = orb_ph[orb_slot] * ORB_SPD[s] + (float)s * 1.37f;
                float tr_a = pl_a - (ORB_SPD[s] >= 0.0f ? 1.0f : -1.0f) * (0.10f + 0.24f * dp);
                for (i = 0; i <= ORB_SEGS + 2; i++) {
                    float a = (i <= ORB_SEGS) ? (FM_TWO_PI * (float)i / (float)ORB_SEGS)
                                              : ((i == ORB_SEGS + 1) ? pl_a : tr_a);
                    float rr = (i <= ORB_SEGS)
                        ? (r * (1.0f + (live ? fm_ripple * pv_sin(a * (float)(3 + s) + phase * 6.0f) : 0.0f)))
                        : r;
                    float x0 = rr * pv_cos(a), z0 = rr * pv_sin(a);
                    float y1 = -z0 * si, z1 = z0 * ci;
                    float x2 = x0 * cyaw + z1 * syaw, z2 = -x0 * syaw + z1 * cyaw;
                    float y3 = y1 * cos_cam + z2 * sin_cam, z3 = -y1 * sin_cam + z2 * cos_cam;
                    float p = persp_d / (persp_d - z3);
                    int32_t pad = (i <= ORB_SEGS) ? 0 : 1;
                    int16_t px = (int16_t)clampi(cx + pv_irnd(x2 * p), FX_VIZ_X0 + pad, FX_VIZ_X1 - pad);
                    int16_t py = (int16_t)clampi(ocy + pv_irnd(y3 * p), FX_VIZ_Y0 + pad, FX_VIZ_Y1 - pad);
                    int16_t pz = (int16_t)pv_irnd(z3 * 16.0f);
                    if (i <= ORB_SEGS) { sx[s][i] = px; sy[s][i] = py; sz[s][i] = pz; }
                    else if (i == ORB_SEGS + 1) { px_pl[s] = px; py_pl[s] = py; pz_pl[s] = pz; }
                    else { tx_pl[s] = px; ty_pl[s] = py; tz_pl[s] = pz; }
                }
            }

            for (pass = 0; pass < 2; pass++) {
                if (pass == 1) {
                    int32_t halo_r = 6 + pv_irnd((0.3f * dp + 0.7f * env) * 4.5f);
                    uint16_t halo_c = live ? CR_GREEN_DIM : (br > 0.35f ? CR_YELLOW_DIM : C_LINE);
                    pv_circ((float)cx, (float)(ocy - PV_Y0), (float)halo_r, halo_c, 0);
                    fxv_rect(cx - 3, ocy - 2, 7, 5, live ? CR_YELLOW : CR_YELLOW_DIM);
                    fxv_rect(cx - 2, ocy - 3, 5, 7, live ? CR_YELLOW : CR_YELLOW_DIM);
                    fxv_rect(cx - 1, ocy - 1, 3, 3, live ? CR_WHITE : CR_YELLOW);
                }
                for (s = 0; s < n_active; s++) {
                    int tilted = (TILT_K[s] > 0.25f || TILT_K[s] < -0.25f);
                    uint16_t col_back = (live && tilted) ? CR_GREEN_DIM : C_DIM;
                    uint16_t col_front = live
                        ? (tilted ? CR_GREEN : CR_YELLOW)
                        : (tilted ? CR_YELLOW : CR_YELLOW_DIM);
                    uint16_t col = (pass == 0) ? col_back : col_front;
                    for (i = 0; i < ORB_SEGS; i++) {
                        int32_t zm = (int32_t)sz[s][i] + (int32_t)sz[s][i + 1];
                        if ((pass == 0 && zm < 0) || (pass == 1 && zm >= 0)) {
                            fxv_line(sx[s][i], sy[s][i], sx[s][i + 1], sy[s][i + 1], col);
                        }
                    }
                    if (dp > 0.35f && ((pass == 0 && tz_pl[s] < 0) || (pass == 1 && tz_pl[s] >= 0))) {
                        fxv_rect(tx_pl[s], ty_pl[s], 2, 2, (live && tilted) ? CR_GREEN_DIM : CR_YELLOW_DIM);
                    }
                    if ((pass == 0 && pz_pl[s] < 0) || (pass == 1 && pz_pl[s] >= 0)) {
                        if (pass == 0) {
                            fxv_rect(px_pl[s], py_pl[s], 2, 2, live ? CR_YELLOW_DIM : C_GRAY);
                        } else {
                            uint16_t pc = live ? (tilted ? CR_WHITE : CR_GREEN) : CR_YELLOW;
                            fxv_rect(px_pl[s] - 1, py_pl[s] - 1, 3, 3, pc);
                        }
                    }
                }
            }
        }
    }
}

/* =================================================== REVERB (VERBATIM CRESCENT) === */
static APP_MINSIZE __attribute__((noinline)) void draw_fx_reverb_fl(float decay, float lo_damp, float hi_damp,
                                                                    float diff, float width, float mix,
                                                                    float raw_env_in, float raw_env_wet)
{
    enum { MAX_R = 7, MAX_BIG = 14, MAX_SMALL = 30, MAX_GRAINS = 80 };
    static const float TILT_K[MAX_R]   = { 0.08f,  0.85f, -0.92f,  0.52f, -0.68f,  0.98f, -0.40f};
    static const float BASE_YAW[MAX_R] = { 0.00f,  0.55f, -0.62f,  1.15f, -1.05f,  0.28f, -0.88f};
    static const float ORB_SPD[MAX_R]  = { 0.90f, -0.68f,  0.54f, -0.42f,  0.34f, -0.26f,  0.20f};
    static float rev_orb_ph, rev_t;
    static uint32_t rev_orb_ms;
    const int32_t cx = (FX_VIZ_X0 + FX_VIZ_X1) / 2, cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2;
    int active    = (mix > 0.001f);
    float env_in  = active ? fm_clampf(raw_env_in * 2.2f, 0.0f, 1.0f) : 0.0f;
    float env_wet = active ? fm_clampf(raw_env_wet * 2.4f, 0.0f, 1.0f) : 0.0f;
    int live = active && (env_in > 0.02f || env_wet > 0.02f);
    uint32_t now_ms = plat_ms();
    float dt_s = rev_orb_ms ? (float)(now_ms - rev_orb_ms) * 0.001f : 0.0f;
    float t;
    const float cos_cam = 0.9553f, sin_cam = 0.2955f, persp_d = 320.0f;
    float reach = 0.40f + 0.60f * decay + 0.95f * decay * decay;
    float base_r = 72.0f + 22.0f * width;
    float tilt_amp = 1.25f * width;
    float y_spread = diff * diff * 86.0f * (0.65f + 0.45f * reach);
    int32_t n_rings = 3 + pv_irnd(decay * 4.0f);
    int32_t n_big   = pv_irnd((1.0f - lo_damp) * (float)MAX_BIG);
    int32_t n_small = pv_irnd((1.0f - hi_damp) * (float)MAX_SMALL);
    int32_t n_grain = 26 + pv_irnd((0.35f * decay + 0.65f * diff) * (float)(MAX_GRAINS - 26));
    float r_rad[MAX_R], r_ci[MAX_R], r_si[MAX_R], r_cy[MAX_R], r_sy[MAX_R];
    int32_t k, i, pass;
    rev_orb_ms = now_ms;
    if (dt_s > 0.25f) dt_s = 0.25f;
    if (glo.visuals) dt_s = 0.0f;
    if (active && live) {
        rev_orb_ph += dt_s * (0.55f + 0.45f * (1.0f - decay * 0.4f));
        if (rev_orb_ph > 10000.0f) rev_orb_ph -= 10000.0f;
        rev_t += dt_s;
        if (rev_t > 10000.0f) rev_t -= 10000.0f;
    }
    t = rev_t;
    if (n_rings > MAX_R) n_rings = MAX_R;

    for (k = 0; k < n_rings; k++) {
        float u = ((float)k + 0.65f) / (float)n_rings;
        float inc = TILT_K[k] * tilt_amp;
        float yaw = BASE_YAW[k] + (width > 0.04f ? t * 0.12f * ORB_SPD[k] : 0.0f);
        r_rad[k] = (0.20f + 0.80f * fm_sqrtf(u)) * reach * base_r * (1.0f + 0.04f * env_wet);
        r_ci[k] = pv_cos(inc); r_si[k] = pv_sin(inc);
        r_cy[k] = pv_cos(yaw); r_sy[k] = pv_sin(yaw);
    }

    for (pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            float pr = (8.0f + 12.0f * env_wet + 2.0f * pv_sin(t * 3.0f)) * (0.75f + 0.18f * fm_minf(reach, 1.5f));
            uint16_t pc = live ? CR_GREEN : CR_GREEN_DIM;
            for (i = 0; i < 24; i++) {
                float a = FM_TWO_PI * (float)i / 24.0f;
                int32_t wx = cx + pv_irnd(pr * pv_cos(a));
                int32_t wy = cy + pv_irnd(pr * sin_cam * pv_sin(a));
                fx_pset(wx, wy, pc);
            }
            fxv_rect(cx - 2, cy - 1, 5, 3, live ? CR_YELLOW : CR_YELLOW_DIM);
            fxv_rect(cx - 1, cy - 2, 3, 5, live ? CR_YELLOW : CR_YELLOW_DIM);
            fx_pset(cx, cy, env_in > 0.04f ? CR_WHITE : CR_GREEN);
        }

        {
            float r_max = base_r * reach * 1.15f;
            for (i = 0; i < n_grain; i++) {
                uint32_t h = (uint32_t)(i * 73 + 19);
                float a = fx_hashf(h) * FM_TWO_PI + t * (0.12f + 0.24f * fx_hashf(h + 1u)) * ((i & 1) ? 1.0f : -1.0f);
                float gr = (0.14f + 0.86f * fm_sqrtf(fx_hashf(h + 2u))) * r_max;
                float gx0 = gr * pv_cos(a), gz0 = gr * pv_sin(a);
                float gy0 = (fx_hashf(h + 3u) * 2.0f - 1.0f) * y_spread;
                float y3 = gy0 * cos_cam + gz0 * sin_cam;
                float z3 = -gy0 * sin_cam + gz0 * cos_cam;
                if ((pass == 0 && z3 >= 0.0f) || (pass == 1 && z3 < 0.0f) || z3 >= persp_d - 40.0f) continue;
                {
                    float p = persp_d / (persp_d - z3);
                    int32_t px = cx + pv_irnd(gx0 * p);
                    int32_t py = cy + pv_irnd(y3 * p);
                    if (px >= FX_VIZ_X0 && px <= FX_VIZ_X1 && py >= FX_VIZ_Y0 && py <= FX_VIZ_Y1) {
                        uint16_t gc = (pass == 0)
                            ? (hi_damp < 0.55f ? C_DIM : RGB(40, 22, 8))
                            : ((i % 7 == 0 && hi_damp < 0.6f && live) ? CR_WHITE
                               : (mix > 0.25f ? CR_YELLOW_DIM : C_DIM));
                        fxv_pset(px, py, gc);
                    }
                }
            }
        }

        for (i = 0; i < n_big; i++) {
            int32_t rk = i % n_rings;
            float rad = r_rad[rk] * (0.86f + 0.22f * fx_hashf((uint32_t)(i * 23 + 5)));
            float spd = ORB_SPD[rk] * (0.65f + 0.55f * fx_hashf((uint32_t)(i * 31 + 11)));
            float a = fx_hashf((uint32_t)(i * 41 + 3)) * FM_TWO_PI + rev_orb_ph * spd;
            float x0 = rad * pv_cos(a), z0 = rad * pv_sin(a);
            float y_off = (fx_hashf((uint32_t)(i * 61 + 17)) * 2.0f - 1.0f) * y_spread * 0.78f;
            float y1 = -z0 * r_si[rk] + y_off, z1 = z0 * r_ci[rk];
            float x2 = x0 * r_cy[rk] + z1 * r_sy[rk], z2 = -x0 * r_sy[rk] + z1 * r_cy[rk];
            float y3 = y1 * cos_cam + z2 * sin_cam, z3 = -y1 * sin_cam + z2 * cos_cam;
            if ((pass == 0 && z3 >= 0.0f) || (pass == 1 && z3 < 0.0f) || z3 >= persp_d - 40.0f) continue;
            {
                float p = persp_d / (persp_d - z3);
                int32_t px = cx + pv_irnd(x2 * p);
                int32_t py = cy + pv_irnd(y3 * p);
                if (px >= FX_VIZ_X0 + 2 && px <= FX_VIZ_X1 - 2 && py >= FX_VIZ_Y0 + 2 && py <= FX_VIZ_Y1 - 2) {
                    if (pass == 0) {
                        fxv_rect(px - 1, py - 1, 3, 3, CR_YELLOW_DIM);
                    } else {
                        uint16_t rim = (live && (i % 4 == 0)) ? CR_GREEN : CR_YELLOW;
                        fxv_rect(px - 2, py - 1, 5, 3, CR_YELLOW_DIM);
                        fxv_rect(px - 1, py - 2, 3, 5, CR_YELLOW_DIM);
                        fxv_rect(px - 1, py - 1, 3, 3, rim);
                        fxv_pset(px, py, CR_WHITE);
                    }
                }
            }
        }

        for (i = 0; i < n_small; i++) {
            int32_t rk = (i * 5 + 1) % n_rings;
            float rad = r_rad[rk] * (0.82f + 0.28f * fx_hashf((uint32_t)(i * 17 + 7)));
            float spd = ORB_SPD[rk] * (1.25f + 0.90f * fx_hashf((uint32_t)(i * 19 + 13)));
            float a = fx_hashf((uint32_t)(i * 53 + 29)) * FM_TWO_PI + t * spd;
            float x0 = rad * pv_cos(a), z0 = rad * pv_sin(a);
            float y_off = (fx_hashf((uint32_t)(i * 71 + 23)) * 2.0f - 1.0f) * y_spread * 0.92f;
            float y1 = -z0 * r_si[rk] + y_off, z1 = z0 * r_ci[rk];
            float x2 = x0 * r_cy[rk] + z1 * r_sy[rk], z2 = -x0 * r_sy[rk] + z1 * r_cy[rk];
            float y3 = y1 * cos_cam + z2 * sin_cam, z3 = -y1 * sin_cam + z2 * cos_cam;
            if ((pass == 0 && z3 >= 0.0f) || (pass == 1 && z3 < 0.0f) || z3 >= persp_d - 40.0f) continue;
            {
                float p = persp_d / (persp_d - z3);
                int32_t px = cx + pv_irnd(x2 * p);
                int32_t py = cy + pv_irnd(y3 * p);
                if (px >= FX_VIZ_X0 + 1 && px <= FX_VIZ_X1 - 1 && py >= FX_VIZ_Y0 + 1 && py <= FX_VIZ_Y1 - 1) {
                    uint16_t sc = (pass == 0) ? C_GRAY : ((i % 3 == 0) ? CR_WHITE : CR_YELLOW);
                    fxv_pset(px, py, sc);
                }
            }
        }
    }
}

/* =================================================== BEADS (VERBATIM CRESCENT) === */
static __attribute__((noinline)) void beads_wire_pt(float u, float time01, float fb, float pluck_phase, float env_in, int32_t *ox, int32_t *oy)
{
    const int32_t cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2;
    float s = 2.0f * fm_clampf(u, 0.0f, 1.0f) - 1.0f;
    float x_lin = s;
    float y_lin = 0.12f * fm_sinf(FM_PI * s);
    float x_fold = -fm_sinf(1.5f * FM_PI * s);
    float y_fold = 0.95f * s;
    float x = x_lin + (x_fold - x_lin) * fb;
    float y = y_lin + (y_fold - y_lin) * fb;
    float span_x = 34.0f + 62.0f * fm_clampf(time01, 0.0f, 1.0f);
    float span_y = (18.0f + 12.0f * fm_clampf(time01, 0.0f, 1.0f)) * FX_VS;
    float vib = (0.24f * env_in) * fm_sinf(u * 16.0f - pluck_phase * 8.5f);
    *ox = 120 + pv_irnd(x * span_x);
    *oy = cy + pv_irnd((y + vib) * span_y);
}

static APP_MINSIZE __attribute__((noinline)) void draw_fx_beads_fl(float time01, float size01, float dens, float fb,
                                                                   float mix, float raw_env_in, float raw_env_wet)
{
    float env_in = raw_env_in > 0.002f ? fm_sqrtf(fm_clampf(raw_env_in * 7.0f, 0.0f, 1.0f)) : 0.0f;
    float env_wet = raw_env_wet > 0.003f ? fm_sqrtf(fm_clampf(raw_env_wet * 9.0f, 0.0f, 1.0f)) : 0.0f;
    int wet_audible = env_wet > 0.0f && mix > 0.01f;
    float wire_len = fm_clampf(time01, 0.0f, 1.0f);
    float u_time = 0.12f + wire_len * 0.76f;
    int32_t i, px = 0, py = 0, tx, ty;
    int ng = 0, last_g = 0;
    const fx_bd_grain_t *grs = fx_beads_grains_ptr(&ng, &last_g);

    /* Sinuous folding wire spine */
    {
        uint16_t wcol = env_in > 0.05f ? C_GRAY : (mix > 0.12f ? C_DIM : C_LINE);
        for (i = 0; i <= 72; i++) {
            int32_t x, y;
            beads_wire_pt((float)i / 72.0f, wire_len, fb, fx_in_phase[0], env_in, &x, &y);
            if (i > 0) fxv_line(px, py, x, y, wcol);
            px = x; py = y;
        }
        beads_wire_pt(0.0f, wire_len, fb, fx_in_phase[0], env_in, &px, &py);
        fxv_line(px, py - 2, px, py + 2, C_GRAY);
        beads_wire_pt(1.0f, wire_len, fb, fx_in_phase[0], env_in, &px, &py);
        fxv_line(px, py - 2, px, py + 2, C_GRAY);
    }

    beads_wire_pt(u_time, wire_len, fb, fx_in_phase[0], env_in, &tx, &ty);
    {
        uint16_t cc = (env_in > 0.0f || wet_audible) ? CR_GREEN : CR_GREEN_DIM;
        fx_pset(tx, ty + 6, cc);
        fx_pset(tx - 1, ty + 7, cc); fx_pset(tx + 1, ty + 7, cc);
        fx_pset(tx - 2, ty + 8, CR_GREEN_DIM); fx_pset(tx + 2, ty + 8, CR_GREEN_DIM);
    }

    {
        int32_t base_r = 2 + pv_irnd(size01 * 3.0f);
        int32_t popped = 0;

        if (fb > 0.06f) {
            int32_t n_fb = 1 + (int32_t)(fb * 6.0f);
            float travel = fx_wet_phase[0] * (0.14f + 0.14f * fb);
            for (i = 0; i < n_fb; i++) {
                float uf = u_time + 0.09f + (float)i * (0.08f + 0.04f * fb) + travel;
                int32_t rx, ry, rr;
                uf -= fm_floorf((uf - 0.06f) / 0.89f) * 0.89f;
                beads_wire_pt(uf, wire_len, fb, fx_in_phase[0], env_in, &rx, &ry);
                rr = base_r - (i / 2);
                if (rr < 2) rr = 2;
                fx_draw_ring_bead(rx, ry, rr, (wet_audible && i < 3) ? CR_YELLOW : (i < 3 ? CR_YELLOW_DIM : C_DIM));
            }
        }

        if (dens >= 0.04f) {
            int32_t n_seed = 2 + (int32_t)(dens * 5.0f);
            for (i = 0; i < n_seed; i++) {
                float off = fx_bellf((uint32_t)(i * 67 + 23)) * (0.28f + 0.14f * fb);
                float us = fm_clampf(u_time + off, 0.06f, 0.94f);
                int32_t sx, sy, sr = base_r > 2 ? base_r - 1 : 2;
                beads_wire_pt(us, wire_len, fb, fx_in_phase[0], env_in, &sx, &sy);
                fx_draw_3d_bead(sx, sy, sr, CR_YELLOW_DIM, C_DIM, 1);
            }
        }

        if (wet_audible && grs && ng > 0) {
            for (i = 0; i < ng; i++) {
                const fx_bd_grain_t *g = &grs[i];
                float prog, env, offset, ug;
                int32_t bx, by, br, fresh;
                if (g->len <= 1.0f || g->age >= g->len) continue;
                popped++;
                prog = fm_clampf(g->age / g->len, 0.0f, 1.0f);
                env = fm_sinf(prog * FM_PI);
                offset = fx_bellf((uint32_t)(i * 71 + 13)) * (0.24f + 0.16f * fb);
                ug = fm_clampf(u_time + offset, 0.05f, 0.95f);
                beads_wire_pt(ug, wire_len, fb, fx_in_phase[0], env_in, &bx, &by);
                br = pv_irnd((float)base_r * (0.65f + 0.50f * env));
                if (br < 2) br = 2;
                if (br > 5) br = 5;
                fresh = (i == last_g && prog < 0.55f);
                if (fresh)
                    fx_draw_3d_bead(bx, by, br, CR_GREEN, CR_GREEN_DIM, 1);
                else if (env > 0.25f)
                    fx_draw_3d_bead(bx, by, br, CR_YELLOW, CR_YELLOW_DIM, 1);
            }
        }

        if (popped == 0 && dens < 0.04f)
            fx_draw_3d_bead(tx, ty, base_r, env_in > 0.0f ? CR_YELLOW : CR_YELLOW_DIM, C_DIM, 1);
    }
}

/* =================================================== PING PONG (VERBATIM CRESCENT) === */
static void draw_fx_pingpong_fl(float div01, float fb01, float tone, float width, uint16_t tempo_bpm, float raw_env_wet)
{
    static const float pp_divs[6] = { 0.125f, 0.25f, 0.375f, 0.5f, 0.75f, 1.0f };
    const int32_t cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2, hmax = (FX_VIZ_Y1 - FX_VIZ_Y0) / 2 - 4;
    const int32_t ymin = FX_VIZ_Y0 + 4, ymax = FX_VIZ_Y1 - 4;
    int di = (int)(div01 * 5.99f);
    if (di < 0) di = 0; else if (di > 5) di = 5;
    float time_s = (60.0f / (float)(tempo_bpm < 20u ? 120u : tempo_bpm)) * pp_divs[di];
    float fb = 0.95f * fb01;
    float gap = 8.0f + 104.0f * fm_clampf(time_s / 0.544f, 0.0f, 1.0f) / 4.0f;
    int32_t y_shift = -(int32_t)((tone - 0.5f) * 2.0f * (float)(hmax / 2));
    int live = raw_env_wet > 0.004f;
    int32_t now = live ? (int32_t)(fx_wet_phase[0] / (time_s > 0.01f ? time_s : 0.01f)) % 8 : -1, k;
    float a = 1.0f;
    fxv_line(120, cy - hmax, 120, cy + hmax, C_LINE);
    for (k = 1; k <= 8; k++) {
        int side = (k & 1) ? -1 : 1;
        float dist = gap * (float)((k + 1) / 2) * (0.25f + 0.75f * width) + 4.0f;
        int32_t x = 120 + side * (int32_t)dist, h, ty0, ty1;
        uint16_t col;
        if (k == 1) a = 0.5f + 0.5f * width; else a *= fb;
        h = (int32_t)(a * (float)hmax);
        if (x < FX_VIZ_X0 || x > FX_VIZ_X1 || h < 1) break;
        ty0 = cy + y_shift - h;
        ty1 = cy + y_shift + h;
        if (ty0 < ymin) ty0 = ymin;
        if (ty1 > ymax) ty1 = ymax;
        col = (k - 1) == now ? CR_GREEN : (tone > 0.5f || k < 3 ? CR_YELLOW : CR_YELLOW_DIM);
        if (ty1 >= ty0)
            fxv_rect(x - 1, ty0, 3, ty1 - ty0 + 1, col);
    }
}

/* =================================================== TAPE DELAY (VERBATIM CRESCENT) === */
static __attribute__((noinline)) void draw_fx_tape_delay_fl(float time01, float fb, float tone, float drive,
                                                            float wear, uint16_t tempo_bpm,
                                                            float raw_env_in, float raw_env_wet)
{
    float bpm_s = 60.0f / (float)(tempo_bpm < 20u ? 120u : tempo_bpm);
    float time_s = fm_clampf(0.04f + time01 * time01 * bpm_s, 0.02f, 0.54f);
    float time_norm = fm_sqrtf(fm_clampf(time_s * 1.8f, 0.0f, 1.0f));
    int live = raw_env_wet > 0.003f || raw_env_in > 0.002f;
    int live_in = raw_env_in > 0.004f;
    int live_wet = raw_env_wet > 0.004f;
    float env = fm_sqrtf(fm_clampf((raw_env_wet + raw_env_in) * 6.0f, 0.0f, 1.0f));
    const int32_t cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2 - 4;
    const int32_t lx = 68, rx = 172, R = 24, r_hub = 7;
    const int32_t head_y = FX_VIZ_Y1 - 12;
    const int32_t top_y = cy - R;
    const int32_t pack_r = r_hub + 5 + (int32_t)(fb * 9.0f);
    const int32_t half_sep = 8 + pv_irnd(time_norm * 32.0f);
    const int32_t wx = 120 - half_sep;
    const int32_t rxh = 120 + half_sep;
    float speed = 0.75f / (0.12f + time_s);
    float ang = -fx_wet_phase[0] * speed;
    int32_t phase_px = (int32_t)fm_floorf(fx_wet_phase[0] * speed * 14.0f);
    int32_t s_idx, i, x;
    uint16_t tape_col = (fb > 0.85f && live) ? CR_GREEN
                      : (live ? CR_YELLOW : ((tone > 0.45f || drive > 0.45f) ? CR_YELLOW_DIM : C_DIM));
    uint16_t loop_col = (fb > 0.85f && live) ? CR_GREEN_DIM
                      : (fb > 0.30f ? (live ? CR_YELLOW_DIM : C_GRAY) : C_DIM);
    uint16_t reel_col = live ? CR_YELLOW_DIM : C_GRAY;

    for (s_idx = 0; s_idx < 2; s_idx++) {
        int32_t cx = s_idx == 0 ? lx : rx;
        float a0 = ang + (s_idx ? 0.55f : 0.0f);
        for (i = 0; i < 96; i++) {
            float a = FM_TWO_PI * (float)i / 96.0f;
            float ca = fm_cosf(a), sa = fm_sinf(a);
            fx_pset(cx + pv_irnd((float)(R - 1) * ca), cy + pv_irnd((float)(R - 1) * sa), reel_col);
            if ((i % 3) == 0)
                fx_pset(cx + pv_irnd((float)pack_r * ca), cy + pv_irnd((float)pack_r * sa), loop_col);
            if ((i & 3) == 0)
                fx_pset(cx + pv_irnd((float)r_hub * ca), cy + pv_irnd((float)r_hub * sa), CR_WHITE);
        }
        for (i = 0; i < 3; i++) {
            float a = a0 + (float)i * (FM_TWO_PI / 3.0f);
            float ca = fm_cosf(a), sa = fm_sinf(a);
            fxv_line(cx + pv_irnd((float)(r_hub + 2) * ca), cy + pv_irnd((float)(r_hub + 2) * sa),
                    cx + pv_irnd((float)(R - 4) * ca), cy + pv_irnd((float)(R - 4) * sa),
                    live ? CR_WHITE : C_GRAY);
        }
    }

    for (x = lx; x <= rx; x++) {
        float u = (float)(x - lx) / (float)(rx - lx);
        float win = fm_sinf(u * 3.14159265f);
        float jit = wear * 1.6f * win * fm_sinf(u * 11.0f - fx_wet_phase[0] * 8.0f);
        int32_t ty = top_y + pv_irnd(jit);
        int32_t m = (x + phase_px) & 15;
        uint16_t pc = (m == 0 && (live || fb > 0.25f)) ? (fb > 0.85f ? CR_GREEN : CR_YELLOW) : loop_col;
        fx_pset(x, ty, pc);
    }
    for (s_idx = 0; s_idx < 2; s_idx++) {
        int32_t cx = s_idx == 0 ? lx : rx;
        float deg0 = s_idx == 0 ? 270.0f : 50.0f;
        int32_t prev_x = 0, prev_y = 0;
        for (i = 0; i <= 28; i++) {
            float a = (deg0 - 140.0f * ((float)i / 28.0f)) * (3.14159265f / 180.0f);
            int32_t px = cx + pv_irnd((float)R * fm_cosf(a));
            int32_t py = cy + pv_irnd((float)R * fm_sinf(a));
            if (i == 0 && s_idx == 1) fxv_line(rx + 6, head_y, px, py, loop_col);
            if (i > 0) fxv_line(prev_x, prev_y, px, py, loop_col);
            prev_x = px; prev_y = py;
        }
        if (s_idx == 0) fxv_line(prev_x, prev_y, lx - 6, head_y, loop_col);
    }
    fxv_rect(lx - 8, head_y - 2, 4, 4, C_GRAY);
    fxv_rect(rx + 4, head_y - 2, 4, 4, C_GRAY);

    for (x = lx - 4; x <= rx + 4; x++) {
        float u = (float)(x - (lx - 4)) / (float)((rx + 4) - (lx - 4));
        float win = fm_sinf(u * 3.14159265f);
        float jit = win * (wear * 3.2f * fm_sinf(u * 14.0f + fx_wet_phase[0] * 9.0f)
                         + wear * wear * 1.8f * fm_sinf(u * 37.0f - fx_wet_phase[0] * 17.0f));
        int32_t ty = head_y + pv_irnd(jit);
        int between_heads = (x >= wx && x <= rxh);
        uint16_t pc = between_heads ? tape_col : loop_col;
        if (between_heads && live && (((x - phase_px) & 11) == 0)) pc = CR_WHITE;
        if (wear > 0.15f && ((((uint32_t)x * 2654435761u) ^ (uint32_t)(fx_wet_phase[0] * 31.0f)) & 31u)
            < (uint32_t)(wear * 9.0f))
            pc = live ? CR_WHITE : C_GRAY;
        fx_pset(x, ty, pc);
        if (between_heads && (env > 0.25f || (drive > 0.45f && live)))
            fx_pset(x, ty - 1, (fb > 0.85f || drive > 0.78f) ? CR_GREEN_DIM : CR_YELLOW_DIM);
    }

    fxv_rect(wx - 6, head_y - 5, 13, 10, C_BLACK);
    fxv_outline(wx - 6, head_y - 5, 13, 10,
            live_in ? (drive > 0.70f ? CR_YELLOW : CR_WHITE) : (drive > 0.50f ? CR_YELLOW_DIM : C_GRAY));
    fxv_line(wx, head_y - 4, wx, head_y + 3,
            live_in ? CR_WHITE : ((live || drive > 0.35f) ? CR_YELLOW : CR_YELLOW_DIM));
    fxv_rect(rxh - 6, head_y - 5, 13, 10, C_BLACK);
    fxv_outline(rxh - 6, head_y - 5, 13, 10, live_wet ? CR_WHITE : C_GRAY);
    fxv_line(rxh, head_y - 4, rxh, head_y + 3,
            (live_wet || fb > 0.90f) ? CR_GREEN : CR_GREEN_DIM);
}

/* =================================================== CLOUDY STRETCH / LOOP (VERBATIM CRESCENT) === */
static APP_MINSIZE __attribute__((noinline)) void draw_fx_cloudy_stretch_fl(float pos01, float size01, float tex01,
                                                                            float raw_env_in, float raw_env_wet)
{
    cloudy_viz_t viz;
    const void *cbuf = fx_cloudy_buf_ptr();
    const int32_t x0 = FX_VIZ_X0 + 4, x1 = FX_VIZ_X1 - 4, w = x1 - x0;
    const int32_t cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2 + 2;
    const int32_t hmax = (FX_VIZ_Y1 - FX_VIZ_Y0) / 2 - 12;
    int live = raw_env_wet > 0.003f || raw_env_in > 0.002f;
    int32_t win_w = 14 + (int32_t)(size01 * 72.0f);
    int32_t slice_r, slice_l, i;
    memset(&viz, 0, sizeof(viz));
    if (cbuf) cloudy_fx_viz(cbuf, CLOUDY_MODE_STRETCH, &viz);

    if (win_w > w - 4) win_w = w - 4;
    slice_r = x1 - (int32_t)(pos01 * (float)(w - win_w) + 0.5f);
    slice_l = slice_r - win_w;

    fxv_line(x0, cy, x1, cy, C_LINE);

    for (i = 0; i < CLOUDY_WAVE_BINS; i++) {
        int32_t x = x0 + 1 + (i * (w - 2)) / (CLOUDY_WAVE_BINS - 1);
        int32_t amp = viz.active ? (int32_t)viz.wave[i] : 0;
        int32_t h = (amp * (hmax - 4)) / 255;
        int in_slice = x >= slice_l && x <= slice_r;
        uint16_t col = in_slice ? (live ? CR_YELLOW : CR_YELLOW_DIM) : CR_YELLOW_DIM;
        if (h < 1 && amp > 2) h = 1;
        if (h > 0) fxv_line(x, cy - h, x, cy + h, col);
        else if (in_slice) fxv_pset(x, cy, col);
    }

    fxv_line(slice_l, cy - hmax + 2, slice_l + 5, cy - hmax + 2, CR_WHITE);
    fxv_line(slice_l, cy - hmax + 2, slice_l, cy + hmax - 2, CR_WHITE);
    fxv_line(slice_l, cy + hmax - 2, slice_l + 5, cy + hmax - 2, CR_WHITE);
    fxv_line(slice_r - 5, cy - hmax + 2, slice_r, cy - hmax + 2, CR_WHITE);
    fxv_line(slice_r, cy - hmax + 2, slice_r, cy + hmax - 2, CR_WHITE);
    fxv_line(slice_r - 5, cy + hmax - 2, slice_r, cy + hmax - 2, CR_WHITE);

    if (live) {
        float ph = fx_wet_phase[0] * (0.45f / (0.18f + size01 * 0.82f));
        int32_t px;
        ph -= fm_floorf(ph);
        px = slice_l + 1 + (int32_t)(ph * (float)(win_w - 2));
        if (px < slice_l + 1) px = slice_l + 1;
        if (px > slice_r - 2) px = slice_r - 2;
        fxv_rect(px, cy - hmax + 4, 2, hmax * 2 - 8, CR_GREEN);
    }

    if (tex01 > 0.75f && live) {
        int32_t n_mist = 2 + (int32_t)((tex01 - 0.75f) * 48.0f);
        uint32_t seed = (uint32_t)(fx_wet_phase[0] * 20.0f);
        for (i = 0; i < n_mist; i++) {
            uint32_t h1 = (uint32_t)(i * 37 + 11) + seed * 7u;
            int32_t mx = slice_l + 2 + (int32_t)(h1 % (uint32_t)(win_w > 4 ? win_w - 4 : 1));
            int32_t my = cy - hmax + 6 + (int32_t)(((h1 * 29u + (uint32_t)i * 13u) % (uint32_t)(hmax * 2 - 12)));
            fx_pset(mx, my, (i & 1) ? CR_WHITE : CR_YELLOW);
        }
    }
}

static APP_MINSIZE __attribute__((noinline)) void draw_fx_cloudy_loop_fl(float pos01, float size01, float tex01, float fb,
                                                                         float raw_env_in, float raw_env_wet)
{
    cloudy_viz_t viz;
    const void *cbuf = fx_cloudy_buf_ptr();
    const int32_t x0 = FX_VIZ_X0 + 4, x1 = FX_VIZ_X1 - 4, w = x1 - x0;
    const int32_t cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2 + 2;
    const int32_t hmax = (FX_VIZ_Y1 - FX_VIZ_Y0) / 2 - 12;
    int live = raw_env_wet > 0.003f || raw_env_in > 0.002f;
    float del01 = fm_clampf(pos01, 0.0f, 1.0f);
    int32_t n_taps = 1 + (int32_t)(fb * 7.0f), k;
    float gap = 14.0f + del01 * 38.0f;
    float a = 1.0f;
    int32_t stick_w = 2 + (int32_t)(size01 * 9.0f + 0.5f);
    float tone = tex01 < 0.75f ? (tex01 * (1.0f / 0.375f) - 1.0f)
               : (tex01 < 0.85f ? (1.0f - (tex01 - 0.75f) * 10.0f) : 0.0f);
    int32_t y_shift = -(int32_t)(tone * (float)(hmax / 2));
    int32_t ymin = FX_VIZ_Y0 + 6, ymax = FX_VIZ_Y1 - 6;
    int32_t active_k = live ? (int32_t)(fx_wet_phase[0] * (1.5f + 2.5f * (1.0f - del01))) % (n_taps + 1) : -1;

    memset(&viz, 0, sizeof(viz));
    if (cbuf) cloudy_fx_viz(cbuf, CLOUDY_MODE_LOOP, &viz);

    fxv_line(x0, cy, x1, cy, C_LINE);
    fxv_line(x0 + 8, cy - hmax + 4, x0 + 8, cy + hmax - 4, CR_WHITE);
    for (k = 1; k <= n_taps; k++) {
        int32_t tx = x0 + 8 + (int32_t)((float)k * gap);
        int32_t th = (int32_t)(a * (float)(hmax - 6));
        int32_t ty0 = cy + y_shift - th;
        int32_t ty1 = cy + y_shift + th;
        uint16_t col = (k == active_k) ? CR_GREEN : (k <= 2 ? CR_YELLOW : CR_YELLOW_DIM);
        if (tx + stick_w / 2 > x1 - 2 || th < 2) break;
        if (ty0 < ymin) ty0 = ymin;
        if (ty1 > ymax) ty1 = ymax;
        if (ty1 >= ty0)
            fxv_rect(tx - stick_w / 2, ty0, stick_w, ty1 - ty0 + 1, col);
        a *= (0.35f + 0.60f * fb);
    }

    if (viz.active) {
        int32_t hx = x0 + (int32_t)(fm_clampf(viz.head01, 0.0f, 1.0f) * (float)w);
        fxv_line(hx, cy + hmax - 4, hx, cy + hmax, C_GRAY);
    }
}

/* =================================================== BARK DISTORT (VERBATIM CRESCENT) === */
static APP_MINSIZE __attribute__((noinline)) void draw_fx_bark_fl(uint8_t dt, float k0, float level, float k2,
                                                                  float live_in)
{
    const int32_t cy = (FX_VIZ_Y0 + FX_VIZ_Y1) / 2;
    const int32_t bw = 96, bh = 96;
    const int32_t bx0 = FX_VIZ_X0, by0 = cy - bh / 2;
    const int32_t bcx = bx0 + bw / 2, bcy = cy, bhalf = bw / 2 - 4;
    const int32_t wx0 = bx0 + bw + 10, wx1 = FX_VIZ_X1, ww = wx1 - wx0, wh = bh / 2 - 2;
    float mix = (dt == BARK_BYPASS || dt >= N_BARK) ? 0.0f : 1.0f;
    float phase, amp;
    int32_t i, px = 0, py = 0, rail;

    /* Left: true-square transfer box with diagonal unity line + live operating dot */
    fxv_outline(bx0, by0, bw, bh, C_LINE);
    fxv_line(bx0 + 1, bcy, bx0 + bw - 2, bcy, C_LINE);
    fxv_line(bcx, by0 + 1, bcx, by0 + bh - 2, C_LINE);
    fxv_line(bcx - bhalf, bcy + bhalf, bcx + bhalf, bcy - bhalf, C_DIM);

    for (i = 0; i <= 48; i++) {
        float x = -1.0f + 2.0f * (float)i / 48.0f;
        float y = x * (1.0f - mix) + fl_bark_shape(dt, x, k0, k2) * level * mix;
        int32_t sx = bcx + pv_irnd(x * (float)bhalf);
        int32_t sy = bcy - pv_irnd(fm_clampf(y, -1.0f, 1.0f) * (float)bhalf);
        if (i > 0) {
            uint16_t col = (fl_bark_overdriven(dt, x, k0, k2) && mix > 0.05f) ? CR_GREEN : CR_YELLOW;
            fxv_line(px, py, sx, sy, col);
        }
        px = sx; py = sy;
    }

    {
        float dx = live_in > 0.015f ? fm_clampf(live_in, 0.0f, 1.0f) : 0.55f;
        float dy = dx * (1.0f - mix) + fl_bark_shape(dt, dx, k0, k2) * level * mix;
        int32_t sx = bcx + pv_irnd(dx * (float)bhalf);
        int32_t sy = bcy - pv_irnd(fm_clampf(dy, -1.0f, 1.0f) * (float)bhalf);
        uint16_t dc = live_in > 0.015f ? CR_GREEN : CR_GREEN_DIM;
        int32_t ox, oy;
        for (oy = -1; oy <= 1; oy++)
            for (ox = -1; ox <= 1; ox++)
                fx_pset(sx + ox, sy + oy, dc);
        if (live_in > 0.015f) fx_pset(sx, sy, CR_WHITE);
    }

    /* Right: zero line + dashed LEVEL ceiling rails (only when BARK distortion is active) */
    fxv_line(wx0, cy, wx1, cy, C_LINE);
    rail = pv_irnd(level * (float)wh);
    if (mix > 0.05f && rail > 1) {
        for (i = wx0; i <= wx1; i += 6) {
            int32_t j;
            for (j = 0; j < 3 && i + j <= wx1; j++) {
                fx_pset(i + j, cy - rail, C_DIM);
                fx_pset(i + j, cy + rail, C_DIM);
            }
        }
    }

    phase = (live_in > 0.015f && !glo.visuals) ? ((float)(plat_ms() % 4000u) * 0.001f * FM_TWO_PI * 1.25f) : 0.0f;
    amp = live_in > 0.015f ? (0.45f + 0.55f * fm_clampf(live_in, 0.0f, 1.0f)) : 0.94f;

    /* Dry reference wave (dim orange) */
    for (i = 0; i <= ww; i += 2) {
        float u = (float)i / (float)ww;
        float dry = amp * (0.76f * fm_sinf(FM_TWO_PI * 2.0f * u + phase) +
                           0.24f * fm_sinf(FM_TWO_PI * 4.0f * u + phase));
        int32_t sx = wx0 + i;
        int32_t sy = cy - pv_irnd(fm_clampf(dry, -1.05f, 1.05f) * (float)wh);
        if (i > 0) fxv_line(px, py, sx, sy, CR_YELLOW_DIM);
        px = sx; py = sy;
    }

    /* Wet processed wave: FL_ORANGE normally, FL_YELLOW wherever drive/fold/shred/crush bites */
    {
        float hold_px = (dt == BARK_CRUSH && k0 >= 0.01f) ? (1.0f + k0 * k0 * 14.0f) : 1.0f;
        int32_t step = (dt == BARK_CRUSH || dt == BARK_SHRED || dt == BARK_FOLD || dt == BARK_FUZZ) ? 1 : 2;
        for (i = 0; i <= ww; i += step) {
            float u = (float)i / (float)ww;
            float dry = amp * (0.76f * fm_sinf(FM_TWO_PI * 2.0f * u + phase) +
                               0.24f * fm_sinf(FM_TWO_PI * 4.0f * u + phase));
            float src = dry;
            float shaped, wet;
            int32_t sx = wx0 + i, sy;
            if (dt == BARK_CRUSH && hold_px > 1.2f) {
                float u_q = (fm_floorf((float)i / hold_px) * hold_px) / (float)ww;
                src = amp * (0.76f * fm_sinf(FM_TWO_PI * 2.0f * u_q + phase) +
                             0.24f * fm_sinf(FM_TWO_PI * 4.0f * u_q + phase));
            }
            shaped = fl_bark_shape(dt, src, k0, k2);
            wet = dry * (1.0f - mix) + shaped * level * mix;
            sy = cy - pv_irnd(fm_clampf(wet, -1.05f, 1.05f) * (float)wh);
            if (i > 0) {
                uint16_t col = (fl_bark_overdriven(dt, src, k0, k2) && mix > 0.05f) ? CR_GREEN : CR_YELLOW;
                fxv_line(px, py, sx, sy, col);
            }
            px = sx; py = sy;
        }
    }
}

/* =================================================== AMP ENVELOPE (VERBATIM CRESCENT CURVE) === */
static float fl_env_curve_eval(float t, float shape01)
{
    float c_mix = (shape01 - 0.5f) * 2.0f;
    float t2 = t * t;
    return (c_mix < 0.0f) ? (t + (-c_mix) * (t2 - t))
                          : (t + c_mix * ((2.0f * t - t2) - t));
}

static void draw_env_ribbon_fl(float x0, float y0, float x1, float y1, uint16_t col, uint16_t dim_col)
{
    cv_line_aa_clip(x0, y0 + 1.2f, x1, y1 + 1.2f, dim_col, 1, 36, 162);
    cv_line_aa_clip(x0, y0, x1, y1, col, 1, 36, 162);
}

static void draw_env_joint_fl(float x, float y, uint16_t col)
{
    cv_dot_aa_clip(x, y, 2.0f, col, 36, 162);
    cv_dot_aa_clip(x, y, 1.0f, CR_WHITE, 36, 162);
}

static void draw_env_seg_fl(float x0, float y0, float x1, float y1, float shape01, uint16_t col, uint16_t dim_col)
{
    float px = x0, py = y0;
    int32_t i;
    for (i = 1; i <= 16; i++) {
        float t = (float)i * (1.0f / 16.0f);
        float f = fl_env_curve_eval(t, shape01);
        float x = x0 + (x1 - x0) * t;
        float y = y0 + (y1 - y0) * f;
        draw_env_ribbon_fl(px, py, x, y, col, dim_col);
        px = x; py = y;
    }
}

static APP_MINSIZE __attribute__((noinline)) void draw_env_ahd_fl(uint8_t emode, float atk01, float hold01,
                                                                  float dec01, float curve01, float live_env)
{
    const float x0 = 68.0f, x1 = 230.0f, y0 = 46.0f, y1 = 152.0f;
    float wa = 2.0f + atk01 * atk01 * 56.0f;
    float wh = (emode == EMODE_AHD) ? (hold01 * 44.0f) : (emode == EMODE_GATE ? 34.0f : 0.0f);
    float wd = 16.0f + dec01 * 76.0f;
    float xa = x0 + wa;
    float xh = xa + wh;
    float xd = xh + wd;
    if (xd > x1) xd = x1;
    cv_line((int32_t)x0, (int32_t)y1, (int32_t)x1, (int32_t)y1, C_LINE);
    if (wa <= 4.0f) draw_env_ribbon_fl(x0, y1, xa, y0, CR_YELLOW, CR_YELLOW_DIM);
    else draw_env_seg_fl(x0, y1, xa, y0, curve01, CR_YELLOW, CR_YELLOW_DIM);
    if (xh > xa + 0.5f) {
        uint16_t hc = (emode == EMODE_GATE) ? CR_GREEN : CR_YELLOW;
        uint16_t hd = (emode == EMODE_GATE) ? CR_GREEN_DIM : CR_YELLOW_DIM;
        draw_env_ribbon_fl(xa, y0, xh, y0, hc, hd);
    }
    if (dec01 >= 0.995f) draw_env_ribbon_fl(xh, y0, x1, y0, CR_YELLOW, CR_YELLOW_DIM);
    else draw_env_seg_fl(xh, y0, xd, y1, 1.0f - curve01, CR_YELLOW, CR_YELLOW_DIM);
    draw_env_joint_fl(xa, y0, CR_YELLOW);
    if (xh > xa + 2.0f) draw_env_joint_fl(xh, y0, emode == EMODE_GATE ? CR_GREEN : CR_YELLOW);
    if (live_env > 0.01f) {
        float ly = y1 - fm_clampf(live_env, 0.0f, 1.0f) * (y1 - y0);
        cv_line((int32_t)x0, (int32_t)ly, (int32_t)x1, (int32_t)ly, CR_YELLOW_DIM);
        cv_dot_aa_clip(xa, ly, 2.5f, CR_GREEN_DIM, 36, 162);
        cv_dot_aa_clip(xa, ly, 1.6f, CR_GREEN, 36, 162);
        cv_dot_aa_clip(xa, ly, 0.7f, CR_WHITE, 36, 162);
    }
}
