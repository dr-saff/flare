/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Small-canvas renderer (no full framebuffer). Draw text/lines into
 * an off-screen strip, then blit it in one DMA transfer. Pixels are stored
 * byte-swapped (the panel takes RGB565 big-endian). */
typedef struct {               /* proportional, see tools/gen_font.py */
    uint8_t h;
    uint8_t pad;               /* bitmap starts this many pixels left of the pen */
    uint8_t first, last;
    const uint8_t *adv;        /* advance per glyph */
    const uint8_t *bw;         /* bitmap width per glyph (starts FONT_PAD left of the pen) */
    const uint16_t *off;       /* byte offset of each glyph */
    const uint8_t *data;
} felucca_font_t;
#include "felucca_font.h"

#ifndef APP_CANVAS_PX
#define APP_CANVAS_PX (240u * 144u)   /* X0X: the main area, both bands, is 240 x 144 */
#endif
#define CV_MAX APP_CANVAS_PX      /* (app.h may give less: a WiFi build needs the pool; cv_begin keeps to it) */
#ifdef APP_CANVAS_8BIT
typedef uint8_t cv_px_t;
#else
typedef uint16_t cv_px_t;
#endif
static cv_px_t cv_px[CV_MAX] __attribute__((section(".pool")));
static uint32_t cv_w, cv_h;
static int32_t cv_oy;            /* y offset for graph drawing */
static int32_t cv_y0, cv_y1;     /* X0X: the rows drawing may touch (cv_band) */

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define C_BLACK 0x0000u
#define C_WHITE 0xFFFFu              /* accent only: what is being touched / where we are */
/* The screen's five steps, darkest to brightest, plus white; picked as THEME in GLOBAL. */
typedef struct {
    const char *name;
    uint16_t c[5];
} palette_t;
/* X0X: the first three steps are neutral greys in every theme (structure: rules, empty cells,
 * labels); only the two brightest carry the theme's hue (values, highlights). Colour on the
 * screen then means something: a part, a value, an alarm. */
#define NEUTRALS RGB(34, 34, 40), RGB(74, 74, 82), RGB(150, 150, 158)
#ifdef APP_SINGLE_PALETTE
#define C_LINE RGB(34, 34, 40)
#define C_DIM  RGB(74, 74, 82)
#define C_GRAY RGB(150, 150, 158)
#define C_AMB  RGB(80, 220, 120)
#define C_HI   RGB(150, 255, 175)
static inline void palette_set(uint32_t i) { (void)i; }
#else
static const palette_t PALETTES[] = {
    {"GREEN", {NEUTRALS, RGB(80, 220, 120), RGB(150, 255, 175)}},
    {"AMBER", {NEUTRALS, RGB(232, 136, 30), RGB(255, 184, 70)}},
    {"CYAN", {NEUTRALS, RGB(60, 180, 235), RGB(150, 225, 255)}},
    {"RED", {NEUTRALS, RGB(232, 76, 60), RGB(255, 132, 112)}},
    {"MONO", {NEUTRALS, RGB(196, 196, 202), RGB(236, 236, 240)}},
};
#define NPALETTES (sizeof(PALETTES) / sizeof(PALETTES[0]))
static uint16_t pal[5];
#define C_LINE pal[0]                /* 1 rules, separators */
#define C_DIM pal[1]                 /* 2 inactive, empty steps, units */
#define C_GRAY pal[2]                /* 3 labels */
#define C_AMB pal[3]                 /* 4 secondary text */
#define C_HI pal[4]                  /* 5 values, curves */

static void palette_set(uint32_t i)
{
    uint32_t k;
    for (k = 0; k < 5u; k++)
        pal[k] = PALETTES[i % NPALETTES].c[k];
}
#endif

static inline uint16_t swap16(uint32_t c) { return (uint16_t)(((c >> 8) & 0xFFu) | ((c & 0xFFu) << 8)); }

#ifdef APP_CANVAS_8BIT
/* 256-entry RGB565 (byte-swapped) palette generated at startup:
 *   0..215 : 6x6x6 uniform RGB cube (0 = pure black, 215 = pure white)
 * 216..229 : 14 neutral greys (16..224 step 16)
 * 230..244 : 15 Digitakt amber/gold ramp steps (CR_YELLOW 255,184,0 -> black)
 * 245..252 :  8 soft mint green ramp steps (CR_GREEN 150,225,170 -> black)
 *      253 : warm cream ivory (240,232,216)
 *      254 : warm ivory mid / piano key (196,188,174)
 *      255 : alarm red (255,90,70) */
static uint16_t cv_lut[256];
static uint8_t cv_lut_ready;

static void cv_pal_init(void)
{
    uint32_t r, g, b, k;
    for (r = 0; r < 6u; r++)
        for (g = 0; g < 6u; g++)
            for (b = 0; b < 6u; b++)
                cv_lut[r * 36u + g * 6u + b] = swap16(RGB(r * 51u, g * 51u, b * 51u));
    for (k = 0; k < 14u; k++) {
        uint32_t v = (k + 1u) * 16u;
        cv_lut[216u + k] = swap16(RGB(v, v, v));
    }
    for (k = 1u; k <= 15u; k++)
        cv_lut[229u + k] = swap16(RGB(k * 17u, (k * 107u + 7u) / 15u, 0u));
    for (k = 1u; k <= 8u; k++)
        cv_lut[244u + k] = swap16(RGB((k * 255u) >> 3, (k * 224u) >> 3, (k * 72u) >> 3));
    cv_lut[253] = swap16(RGB(240u, 232u, 216u));
    cv_lut[254] = swap16(RGB(196u, 188u, 174u));
    cv_lut[255] = swap16(RGB(255u, 72u, 64u));
    cv_lut_ready = 1u;
}

static uint8_t cv_pack(uint16_t c)
{
    uint32_t r, g, b, g2, mx, mn, ri, gi, bi;
    if (!c) return 0u;
    if (c == RGB(255u, 72u, 64u)) return 255u;
    r = c >> 11;
    g = (c >> 5) & 63u;
    b = c & 31u;
    g2 = g >> 1;
    /* Ramp 1: Flare Orange (#FF6B00: g2 ~= r * 0.42, b ~= 0) */
    if (b <= 2u && r >= 2u) {
        int32_t dg = (int32_t)g2 - (int32_t)((r * 27u + 32u) >> 6);
        if (dg >= -2 && dg <= 2) {
            uint32_t k = (r + 1u) >> 1;
            if (k < 1u) k = 1u;
            if (k > 15u) k = 15u;
            return (uint8_t)(229u + k);
        }
    }
    /* Ramp 2: Solar Yellow (#FFE048: g2 ~= r * 0.88, b ~= r * 0.28) */
    if (r >= 4u && g2 >= 3u && g2 > b + 2u) {
        int32_t dg = (int32_t)g2 - (int32_t)((r * 7u + 4u) >> 3);
        int32_t db = (int32_t)b - (int32_t)((r * 9u + 16u) >> 5);
        if (dg >= -3 && dg <= 3 && db >= -3 && db <= 3) {
            uint32_t k = (r * 9u + 16u) >> 5;
            if (k < 1u) k = 1u;
            if (k > 8u) k = 8u;
            return (uint8_t)(244u + k);
        }
    }
    mx = r > g2 ? (r > b ? r : b) : (g2 > b ? g2 : b);
    mn = r < g2 ? (r < b ? r : b) : (g2 < b ? g2 : b);
    if (r > b && mx - mn <= 3u && r >= g2 && g2 >= b && r >= 22u)
        return r >= 28u ? 253u : 254u;
    if (mx - mn <= 2u) {
        uint32_t y, k;
        if (!mx) return 0u;
        if (mn >= 30u) return 215u;
        y = (r + g2 * 2u + b) >> 2;
        k = (y + 1u) >> 1;
        if (k < 1u) k = 1u;
        if (k > 14u) k = 14u;
        return (uint8_t)(215u + k);
    }
    ri = ((r * 5u + 15u) * 33u + 16u) >> 10;
    gi = ((g * 5u + 31u) * 65u + 32u) >> 12;
    bi = ((b * 5u + 15u) * 33u + 16u) >> 10;
    return (uint8_t)(ri * 36u + gi * 6u + bi);
}

static inline uint16_t cv_unpack(cv_px_t p) { return swap16(cv_lut[p]); }
#else
static inline cv_px_t cv_pack(uint16_t c) { return swap16(c); }
static inline uint16_t cv_unpack(cv_px_t p) { return swap16(p); }
#endif

static void cv_begin(uint32_t w, uint32_t h, uint16_t bg)
{
    uint32_t i, n;
    cv_px_t sbg;
#ifdef APP_CANVAS_8BIT
    if (!cv_lut_ready)
        cv_pal_init();
#endif
    if (w * h > CV_MAX)
        h = CV_MAX / w;
    lcd_sync();                     /* the last blit may still read cv_px */
    cv_w = w;
    cv_h = h;
    cv_oy = cv_y0 = 0;
    cv_y1 = (int32_t)h;
    n = w * h;
    sbg = cv_pack(bg);
    for (i = 0; i < n; i++)
        cv_px[i] = sbg;
}

/* X0X: draw the next things as if the canvas were rows y0 .. y0+h-1 alone (one band of a
 * canvas that holds several, sent in one transfer so the bands change on screen together) */
static void cv_band(int32_t y0, int32_t h)
{
    cv_oy = cv_y0 = y0;
    cv_y1 = y0 + h;
}

static void cv_blit(uint32_t x, uint32_t y)
{
#ifdef APP_CANVAS_8BIT
    lcd_blit_idx(x, y, cv_w, cv_h, cv_px, cv_lut);
#else
    lcd_blit(x, y, cv_w, cv_h, cv_px);
#endif
}

/* canvas rows r0 .. cv_h-1 only, to screen row y + r0 */
static void cv_blit_from(uint32_t x, uint32_t y, uint32_t r0)
{
    if (r0 < cv_h) {
#ifdef APP_CANVAS_8BIT
        lcd_blit_idx(x, y + r0, cv_w, cv_h - r0, cv_px + r0 * cv_w, cv_lut);
#else
        lcd_blit(x, y + r0, cv_w, cv_h - r0, cv_px + r0 * cv_w);
#endif
    }
}

static inline void cv_pset_raw(int32_t x, int32_t y, cv_px_t sc)
{
    y += cv_oy;
    if ((uint32_t)x < cv_w && y >= cv_y0 && y < cv_y1)
        cv_px[(uint32_t)y * cv_w + (uint32_t)x] = sc;
}

static inline void cv_pset(int32_t x, int32_t y, uint16_t c)
{
    cv_pset_raw(x, y, cv_pack(c));
}

static void cv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    int32_t x1 = x + w, y1 = y + h + cv_oy, i;
    cv_px_t sc = cv_pack(c);
    y += cv_oy;                             /* clipped once, then filled row by row */
    if (x < 0)
        x = 0;
    if (y < cv_y0)
        y = cv_y0;
    if (x1 > (int32_t)cv_w)
        x1 = (int32_t)cv_w;
    if (y1 > cv_y1)
        y1 = cv_y1;
    for (; y < y1; y++)
        for (i = x; i < x1; i++)
            cv_px[(uint32_t)y * cv_w + (uint32_t)i] = sc;
}

static void cv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int32_t dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy, guard = 2000;
    cv_px_t sc = cv_pack(c);
    while (guard--) {                       /* bounded: a line is never longer than 480 px */
        int32_t e2 = 2 * err;               /* both tests use the same error value */
        cv_pset_raw(x0, y0, sc);
        if (x0 == x1 && y0 == y1)
            break;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* glyph index of a character: lower case folds to upper case when the font
 * has none, anything missing (and C1 controls) draws as '?' */
static uint32_t glyph(const felucca_font_t *f, uint32_t ch)
{
    if (ch >= 'a' && ch <= 'z' && f->last < 'a')
        ch -= 32u;
    if (ch < f->first || ch > f->last || (ch >= 127u && ch < 160u))
        ch = '?';
    return ch - f->first;
}

#ifdef FONT_PACK
/* the next alpha of a packed glyph (tools/gen_font.py FM1_FONT_PACK): t its code (the counts of each length, then the
 * alphas in code order), d the glyph's bits, *bit the next one's index */
static uint32_t font_alpha(const uint8_t *t, const uint8_t *d, uint32_t *bit)
{
    uint32_t len, code = 0, first = 0, at = 0;
    for (len = 0; len < FONT_HUF_LEN; len++) {
        uint32_t n = t[len];
        code |= (uint32_t)(d[*bit >> 3] >> (7u - (*bit & 7u))) & 1u;
        ++*bit;
        if (code - first < n)
            return t[FONT_HUF_LEN + at + code - first];
        at += n;
        first = (first + n) << 1;
        code <<= 1;
    }
    return 0;                                        /* (no code that long: not from gen_font.py) */
}

#if defined(APP_FONT_CACHE) && APP_FONT_CACHE
/* APP_FONT_CACHE bytes (app.h): the packed glyphs drawn lately kept decoded, an alpha a byte, so a glyph drawn again
 * (every frame's labels and digits) costs a read, not its Huffman decode again (about 3.5x fewer instructions a
 * glyph). Slots by the glyph's data address (2^APP_FONT_CACHE_BITS, a glyph each: one taking another's slot decodes
 * again); the bytes taken in turn, all forgotten when the next glyph does not fit. The same alphas, the same pixels */
#define FONT_CACHED 1
#ifndef APP_FONT_CACHE_BITS
#define APP_FONT_CACHE_BITS 7                        /* 2^7 slots (app.h may give more) */
#endif
#define FONT_CACHE_SLOTS (1u << APP_FONT_CACHE_BITS)
_Static_assert(APP_FONT_CACHE >= FONT_BOX_MAX, "APP_FONT_CACHE: at least the largest glyph's box (FONT_BOX_MAX)");
static const uint8_t *fc_gd[FONT_CACHE_SLOTS];      /* a slot's glyph: its coded rows (0: none) */
static uint16_t fc_at[FONT_CACHE_SLOTS];             /* its alphas in fc_px */
static uint8_t fc_px[APP_FONT_CACHE];
static uint32_t fc_used;

/* the n alphas of the glyph whose coded rows are gd (face f), decoded */
static const uint8_t *font_cached(const felucca_font_t *f, const uint8_t *gd, uint32_t n)
{
    uint32_t s = ((uint32_t)(uintptr_t)gd * 2654435761u) >> (32 - APP_FONT_CACHE_BITS), i, bit = 0, prev = 0;
    uint8_t *p;
    _Static_assert(APP_FONT_CACHE <= 65535u, "font_cached: 16 bits an offset");
    if (fc_gd[s] == gd)
        return fc_px + fc_at[s];
    if (fc_used + n > APP_FONT_CACHE) {              /* full: all forgotten */
        for (i = 0; i < FONT_CACHE_SLOTS; i++)
            fc_gd[i] = 0;
        fc_used = 0;
    }
    p = fc_px + fc_used;
    for (i = 0; i < n; i++)
        p[i] = (uint8_t)(prev = font_alpha(f->data + FONT_HUF_SZ * (prev == 0u ? 0u : prev == 15u ? 1u : 2u), gd, &bit));
    fc_gd[s] = gd;
    fc_at[s] = (uint16_t)fc_used;
    fc_used += n;
    return p;
}
#endif
#endif

/* text in colour c, each pixel's coverage blended over what is already on the canvas (an
 * anti-aliased face on a coloured box gets no dark fringe); returns the end x */
static int32_t cv_text(int32_t x, int32_t y, const felucca_font_t *f, const char *s, uint16_t c)
{
    uint32_t r = c >> 11, g = (c >> 5) & 63u, b = c & 31u;
    cv_px_t sc = cv_pack(c);
    for (; *s; s++) {
        uint32_t gi = glyph(f, (uint8_t)*s), w;
        const uint8_t *gd;
        w = f->bw[gi];
        gd = f->data + f->off[gi];
#ifdef FONT_TRIM                     /* (tools/gen_font.py FM1_FONT_TRIM: the glyph's lit box, after its left, top, rows) */
        int32_t bx = x - f->pad + gd[0], by = y + gd[1] + cv_oy;
        uint32_t rows = gd[2];
        gd += 3;
#ifdef FONT_CACHED                   /* (APP_FONT_CACHE: the alphas decoded once, then read; the box clipped once) */
        {
            int32_t x0 = bx < 0 ? -bx : 0, x1 = bx + (int32_t)w > (int32_t)cv_w ? (int32_t)cv_w - bx : (int32_t)w;
            int32_t y0 = by < cv_y0 ? cv_y0 - by : 0, y1 = by + (int32_t)rows > cv_y1 ? cv_y1 - by : (int32_t)rows, i, j;
            const uint8_t *ca = x0 < x1 && y0 < y1 ? font_cached(f, gd, w * rows) : 0;   /* (nothing shown: not decoded) */
            for (j = y0; ca && j < y1; j++) {
                const uint8_t *ar = ca + (uint32_t)j * w;
                cv_px_t *row = &cv_px[(uint32_t)(by + j) * cv_w];
                for (i = x0; i < x1; i++) {
                    uint32_t a = ar[i];
                    cv_px_t *p = &row[(uint32_t)(bx + i)];
                    if (!a)
                        continue;
                    if (a == 15u) {
                        *p = sc;
                    } else {
                        uint32_t bg = cv_unpack(*p);
                        uint32_t br = bg >> 11, bgg = (bg >> 5) & 63u, bb = bg & 31u;
                        uint32_t nr = (r * a + br * (15u - a)) / 15u, ng = (g * a + bgg * (15u - a)) / 15u,
                                 nb = (b * a + bb * (15u - a)) / 15u;
                        *p = cv_pack((uint16_t)((nr << 11) | (ng << 5) | nb));
                    }
                }
            }
            x += f->adv[gi];
            continue;
        }
#else
        {
            uint32_t gx, gy, bpr = (w + 1u) / 2u;
#ifdef FONT_PACK                     /* (FM1_FONT_PACK: the alphas in turn, each by the code for the one before) */
            uint32_t bit = 0, prev = 0;
            (void)bpr;
#endif
            for (gy = 0; gy < rows; gy++)
                for (gx = 0; gx < w; gx++) {
#ifdef FONT_PACK
                    uint32_t a = font_alpha(f->data + FONT_HUF_SZ * (prev == 0u ? 0u : prev == 15u ? 1u : 2u), gd, &bit);
                    prev = a;
#else
                    uint32_t a = gd[gy * bpr + gx / 2u];
                    a = (gx & 1u) ? (a & 15u) : (a >> 4);
#endif
                    int32_t px = bx + (int32_t)gx, py = by + (int32_t)gy;
                    if (!a || (uint32_t)px >= cv_w || py < cv_y0 || py >= cv_y1)
                        continue;
                    if (a == 15u) {
                        cv_px[(uint32_t)py * cv_w + (uint32_t)px] = sc;
                    } else {
                        uint32_t bg = cv_unpack(cv_px[(uint32_t)py * cv_w + (uint32_t)px]);
                        uint32_t br = bg >> 11, bgg = (bg >> 5) & 63u, bb = bg & 31u;
                        uint32_t nr = (r * a + br * (15u - a)) / 15u, ng = (g * a + bgg * (15u - a)) / 15u,
                                 nb = (b * a + bb * (15u - a)) / 15u;
                        cv_px[(uint32_t)py * cv_w + (uint32_t)px] = cv_pack((uint16_t)((nr << 11) | (ng << 5) | nb));
                    }
                }
        }
#endif
#else
        {
            uint32_t gx, gy, bpr = (w + 1u) / 2u;
            for (gy = 0; gy < f->h; gy++)
                for (gx = 0; gx < w; gx++) {
                    uint32_t a = gd[gy * bpr + gx / 2u];
                    int32_t px = x - f->pad + (int32_t)gx, py = y + (int32_t)gy + cv_oy;
                    a = (gx & 1u) ? (a & 15u) : (a >> 4);
                    if (!a || (uint32_t)px >= cv_w || py < cv_y0 || py >= cv_y1)
                        continue;
                    if (a == 15u) {
                        cv_px[(uint32_t)py * cv_w + (uint32_t)px] = sc;
                    } else {
                        uint32_t bg = cv_unpack(cv_px[(uint32_t)py * cv_w + (uint32_t)px]);
                        uint32_t br = bg >> 11, bgg = (bg >> 5) & 63u, bb = bg & 31u;
                        uint32_t nr = (r * a + br * (15u - a)) / 15u, ng = (g * a + bgg * (15u - a)) / 15u,
                                 nb = (b * a + bb * (15u - a)) / 15u;
                        cv_px[(uint32_t)py * cv_w + (uint32_t)px] = cv_pack((uint16_t)((nr << 11) | (ng << 5) | nb));
                    }
                }
        }
#endif
        x += f->adv[gi];
    }
    return x;
}

static int32_t text_w(const felucca_font_t *f, const char *s)
{
    int32_t w = 0;
    for (; *s; s++)
        w += f->adv[glyph(f, (uint8_t)*s)];
    return w;
}

/* one-shot: text in a box, cleared to black, blitted */
static void draw_text_box(uint32_t x, uint32_t y, uint32_t w, const felucca_font_t *f, const char *s,
                          uint16_t c, int align)
{
    int32_t tw = text_w(f, s), tx = 0;
    cv_begin(w, f->h, C_BLACK);
    if (align == 1)
        tx = ((int32_t)w - tw) / 2;
    else if (align == 2)
        tx = (int32_t)w - tw;
    cv_text(tx, 0, f, s, c);
    cv_blit(x, y);
    lcd_sync();                     /* one-shots (boot, crash, UBOOT, update) finish here */
}
