/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#include "app.h"
#include "colors.h"
#include "state.h"
#include "voice.h"
#include "fx.h"
#include "logo_data.h"
#include "fastmath.h"
#include "osc_riftia.h"
#include "rings_dsp.h"
#include "cloudy_fx.h"
#include "fx_sap.h"

#ifndef FM1B_BUILD
#define FM1B_BUILD 0u
#endif

/* Shared store / backup scratch buffer (app.h APP_STORE_BUF / APP_BACKUP_BUF) */
uint8_t flare_store_buf[4096];

/* Physical FM-1 key maps: 16 white keys (steps 1..16) and 11 black keys (T1..T8, FX1, FX2, MASTER) */
static const uint8_t WHITE_KEYS[16] = PLAT_WHITE_KEYS;
static const uint8_t BLACK_KEYS[11] = PLAT_BLACK_KEYS;

/* Active state */
static pattern_t pat;
static glo_cfg_t glo;
static uint8_t   cur_pat_idx = 0u;
static int8_t    queued_pat  = -1;

/* UI navigation */
enum {
    SCR_HOME = 0,
    SCR_EDIT,
    SCR_ENV,
    SCR_FLT,
    SCR_TFX,
    SCR_LFO,
    SCR_SEQ,
    SCR_FX,
    SCR_CHRO,
    SCR_SAVE,
    SCR_GLO,
    N_SCR
};

static uint8_t  screen       = SCR_HOME;
static uint8_t  sel_bus      = 0u;        /* 0..7 = T1..T8, 8 = FX1, 9 = FX2, 10 = MASTER */
static uint8_t  last_trk     = 0u;        /* 0..7 last voice track */
static uint8_t  kmode        = KMODE_PLAY;/* PLAY / SEL / MUTE (cycled by tapping HOME on HOME) */
static uint8_t  chro_mode    = 0u;        /* 1 = all 27 keys chromatic piano (toggled by B_ARP) */
static int8_t   chro_oct     = 0;         /* -3..+3 octave offset in CHRO mode */
static uint8_t  step_page    = 0u;        /* 0..7 (pages 1..8 -> up to 128 steps) */
static uint8_t  tfx_page     = 0u;        /* 0 = BARK main, 1 = BARK Page 2 Ring Mod */
static uint8_t  fx1_page     = 0u;        /* 0 = Main FX1, 1 = Tape Delay Page 2 (Speed/Width/Freeze/Wow) */
static uint8_t  glo_sel      = 0u;        /* GLO menu row */
static uint8_t  save_sel     = 0u;        /* SAVE pattern slot */
static uint8_t  save_act     = 0u;        /* 0=LOAD, 1=SAVE, 2=FACTORY, 3=CLEAR */
static int8_t   held_step    = -1;        /* 0..127 white key currently held for Elektron P-Lock */
static uint8_t  held_step_plocked = 0u;   /* 1 if a knob was turned while holding white key (don't toggle off on release) */
static uint8_t  live_rec     = 0u;
static uint8_t  dirty        = 0u;
static uint32_t save_hold_t0 = 0u;
static uint8_t  save_long_fired = 0u;
static uint32_t toast_until  = 0u;
static char     toast_msg[24];
static uint32_t boot_ms      = 0u;

/* Crescent-style fullscreen scrollable hot-list popup when turning discrete-list encoders */
enum {
    HL_NONE = 0,
    HL_MCH,
    HL_SAMPLE,
    HL_RINGY_SUB,
    HL_BODY_SUB,
    HL_EMODE,
    HL_FLT,
    HL_BARK,
    HL_LFO_WAVE,
    HL_LFO_DEST,
    HL_FX1,
    HL_FX1_SUB,
    HL_FX2,
    HL_SC,
    HL_MDRV
};
#define HOT_LIST_MS     950u
#define HOT_LIST_LUI_MS 1600u
static uint8_t  hot_list       = HL_NONE;
static uint32_t hot_list_until = 0u;

static inline void touch_hot_list(uint8_t hl)
{
    hot_list = hl;
    hot_list_until = plat_ms() + (glo.large_ui ? HOT_LIST_LUI_MS : HOT_LIST_MS);
}

static inline void dismiss_hot_list(void)
{
    hot_list = HL_NONE;
    hot_list_until = 0u;
}

/* Sequencer transport runtime (audio ISR domain) */
static volatile uint8_t seq_running  = 0u;
static volatile uint8_t seq_fire_now = 0u; /* fire step 0 ONCE on first block after PLAY! */
static float    seq_phase    = 0.0f;
static uint32_t seq_tick_cnt = 0u;        /* master 16th step counter */
static uint8_t  trk_step[N_BUS];          /* current step 0..127 per lane */
static uint8_t  trk_bar_cnt[N_BUS];       /* loop iteration count for A:B conditions */
static uint32_t seq_rng      = 0xF1A2E001u;
static uint32_t prev_keys    = 0u;
static uint32_t prev_btns    = 0u;

/* Lock-free UI -> Audio ISR event queue (so UI NEVER mutates voice/arena/FX state directly!) */
enum {
    UIEV_TRIG = 1,
    UIEV_NOTE_OFF,
    UIEV_SYNC_KIT,
    UIEV_PANIC,
    UIEV_LOAD_FACTORY,
    UIEV_LOAD_FLASH,
    UIEV_PLAY_START
};
typedef struct {
    uint8_t kind;
    uint8_t trk;
    int8_t  note;
    uint8_t vel;
} ui_ev_t;
#define UI_EV_Q_LEN 16u
static volatile ui_ev_t  ui_ev_q[UI_EV_Q_LEN];
static volatile uint32_t ui_ev_wr = 0u;
static volatile uint32_t ui_ev_rd = 0u;

static inline void ui_ev_push(uint8_t kind, uint8_t trk, int8_t note, uint8_t vel)
{
    uint32_t w = ui_ev_wr;
    if ((w - ui_ev_rd) >= UI_EV_Q_LEN) return;
    ui_ev_q[w & (UI_EV_Q_LEN - 1u)].kind = kind;
    ui_ev_q[w & (UI_EV_Q_LEN - 1u)].trk  = trk;
    ui_ev_q[w & (UI_EV_Q_LEN - 1u)].note = note;
    ui_ev_q[w & (UI_EV_Q_LEN - 1u)].vel  = vel;
    __asm__ volatile("" ::: "memory");
    ui_ev_wr = w + 1u;
}

/* Core 2 double-buffered handoff */
static uint8_t  fx_two_cores = 0u;
static uint8_t  fx_cur       = 0u;
static float    buf_dry_l[2][256], buf_dry_r[2][256];
static float    buf_sa_l[2][256],  buf_sa_r[2][256];
static float    buf_sb_l[2][256],  buf_sb_r[2][256];
static float    buf_sc[2][256];
static float    buf_out_l[2][256], buf_out_r[2][256];
static fx_cfg_t fx_snap[2];
static uint16_t fx_bpm_snap[2];
static uint32_t fx_n_snap[2];
/* Core 1 / Core 2 parallel track offloading buffers (disjoint per-track masks -> zero races!) */
static float    c1_vtmp[256], c2_vtmp[256];
static float    c2_dry_l[256], c2_dry_r[256];
static float    c2_sa_l[256],  c2_sa_r[256];
static float    c2_sb_l[256],  c2_sb_r[256];
static float    c2_sc[256];
static uint8_t  c2_trk_mask  = 0u;
static int      c2_sel_trk   = 0;
static uint32_t c2_v_n       = 0u;
static volatile uint32_t prof_voice_q8 = 0u, prof_fx_q8 = 0u, prof_fx_only_q8 = 25u << 8;
static volatile uint32_t prof_peak_pct = 0u, prof_late = 0u;
static volatile uint32_t fx_job_ticks = 0u, fx_only_ticks = 0u;
static volatile uint8_t  backup_hold  = 0u;
static volatile uint32_t dbg_nan_cnt  = 0u;
static volatile uint32_t dbg_steps_in_blk = 0u;
static volatile uint32_t dbg_max_steps_blk = 0u;

/* ---------------------------------------------------------- tiny string utils --- */
static void str_set(char *dst, const char *src)
{
    while (*src) *dst++ = *src++;
    *dst = 0;
}

static void str_append(char *dst, const char *src)
{
    while (*dst) dst++;
    while (*src) *dst++ = *src++;
    *dst = 0;
}

static void itoa_dec(int32_t v, char *out)
{
    static const char DIG[] = "0123456789";
    char buf[12];
    int32_t n = 0, j = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    if (v < 0) out[j++] = '-';
    do { buf[n++] = DIG[u % 10u]; u /= 10u; } while (u && n < 11);
    while (n) out[j++] = buf[--n];
    out[j] = 0;
}

static void fmt_signed(int32_t v, const char *suf, char *out)
{
    if (v > 0) { out[0] = '+'; itoa_dec(v, out + 1); }
    else itoa_dec(v, out);
    if (suf && suf[0]) str_append(out, suf);
}

static void fmt_u_suf(int32_t v, const char *suf, char *out)
{
    itoa_dec(v, out);
    if (suf && suf[0]) str_append(out, suf);
}

static void fmt_hex8(uint32_t v, char *out)
{
    static const char HEX[] = "0123456789ABCDEF";
    int i;
    for (i = 7; i >= 0; i--) { out[i] = HEX[v & 0xFu]; v >>= 4; }
    out[8] = 0;
}

static void show_toast(const char *msg)
{
    str_set(toast_msg, msg);
    toast_until = plat_ms() + 1200u;
}

/* ---------------------------------------------------------- Flash Save/Load --- */
#define STATE_MAGIC 0x32544C46u /* "FLT2" */
#define GLO_MAGIC   0x32474C46u /* "FLG2" */

typedef struct {
    uint32_t magic;
    uint8_t  pat_idx;
    char     name[12];
    track_cfg_t trk[N_TRACKS];
    fx_cfg_t fx;
    uint8_t  bus_len[3];
    uint16_t n_steps_packed;
    uint16_t n_locks_packed;
    /* followed by packed non-empty steps + locks */
} state_hdr_t;

typedef struct {
    uint16_t lane_step;
    step_t   st;
} packed_step_t;

typedef struct {
    uint32_t magic;
    glo_cfg_t glo;
} glo_save_t;

static void save_to_flash(void)
{
    state_hdr_t *h = (state_hdr_t *)(void *)flare_store_buf;
    uint32_t off = (uint32_t)sizeof(state_hdr_t);
    uint16_t ns = 0u, nl = 0u;
    int l, s;
    uint32_t i;
    h->magic = STATE_MAGIC;
    h->pat_idx = cur_pat_idx;
    memcpy(h->name, pat.name, sizeof(h->name));
    memcpy(h->trk, pat.trk, sizeof(h->trk));
    h->fx = pat.fx;
    memcpy(h->bus_len, pat.bus_len, sizeof(h->bus_len));
    for (l = 0; l < N_BUS; l++) {
        for (s = 0; s < (int)MAX_STEPS; s++) {
            if (pat.steps[l][s].flags) {
                if (off + sizeof(packed_step_t) <= APP_STORE_PAYLOAD_MAX - 16u) {
                    packed_step_t ps;
                    ps.lane_step = pl_make_key((uint8_t)l, (uint8_t)s);
                    ps.st = pat.steps[l][s];
                    memcpy(flare_store_buf + off, &ps, sizeof(ps));
                    off += (uint32_t)sizeof(ps);
                    ns++;
                }
            }
        }
    }
    for (i = 0; i < MAX_PLOCKS; i++) {
        if (pat.locks[i].key != PL_EMPTY) {
            if (off + sizeof(plock_t) <= APP_STORE_PAYLOAD_MAX) {
                memcpy(flare_store_buf + off, &pat.locks[i], sizeof(plock_t));
                off += (uint32_t)sizeof(plock_t);
                nl++;
            }
        }
    }
    h->n_steps_packed = ns;
    h->n_locks_packed = nl;
    if (plat_store_save(OBJ_STATE, flare_store_buf, off) == 0) {
        dirty = 0u;
        show_toast("SAVED");
    } else {
        show_toast("SAVE ERR");
    }
    {
        glo_save_t gs;
        gs.magic = GLO_MAGIC;
        gs.glo = glo;
        (void)plat_store_save(OBJ_GLO, &gs, (uint32_t)sizeof(gs));
    }
}

static void load_from_flash(void)
{
    int n = plat_store_load(OBJ_STATE, flare_store_buf, APP_STORE_PAYLOAD_MAX);
    if (n >= (int)sizeof(state_hdr_t)) {
        const state_hdr_t *h = (const state_hdr_t *)(const void *)flare_store_buf;
        if (h->magic == STATE_MAGIC) {
            uint32_t off = (uint32_t)sizeof(state_hdr_t);
            uint32_t i;
            flare_load_factory(&pat, 0);
            memset(pat.steps, 0, sizeof(pat.steps));
            plock_clear_all(&pat);
            {
                int l, s;
                for (l = 0; l < N_BUS; l++)
                    for (s = 0; s < (int)MAX_STEPS; s++) {
                        pat.steps[l][s].vel = 100;
                        pat.steps[l][s].cond_micro = (7u << 4) | COND_100;
                    }
            }
            cur_pat_idx = h->pat_idx;
            memcpy(pat.name, h->name, sizeof(pat.name));
            memcpy(pat.trk, h->trk, sizeof(pat.trk));
            pat.fx = h->fx;
            memcpy(pat.bus_len, h->bus_len, sizeof(pat.bus_len));
            for (i = 0; i < h->n_steps_packed && off + sizeof(packed_step_t) <= (uint32_t)n; i++) {
                packed_step_t ps;
                memcpy(&ps, flare_store_buf + off, sizeof(ps));
                off += (uint32_t)sizeof(ps);
                uint8_t lane = (uint8_t)(ps.lane_step >> 7);
                uint8_t step = (uint8_t)(ps.lane_step & 127u);
                if (lane < N_BUS) pat.steps[lane][step] = ps.st;
            }
            for (i = 0; i < h->n_locks_packed && off + sizeof(plock_t) <= (uint32_t)n && i < MAX_PLOCKS; i++) {
                memcpy(&pat.locks[i], flare_store_buf + off, sizeof(plock_t));
                off += (uint32_t)sizeof(plock_t);
            }
            dirty = 0u;
        }
    }
    {
        glo_save_t gs;
        if (plat_store_load(OBJ_GLO, &gs, (uint32_t)sizeof(gs)) == (int)sizeof(gs) && gs.magic == GLO_MAGIC) {
            glo = gs.glo;
            if (glo.tempo_bpm < 40u || glo.tempo_bpm > 240u) glo.tempo_bpm = 124u;
            if (glo.swing < 50u || glo.swing > 75u) glo.swing = 50u;
        }
    }
}

/* Backup hooks */
int  app_backup_playing(void) { return (int)seq_running; }
void app_backup_flush(void)   { if (dirty) save_to_flash(); }
void app_backup_hold(int on)  { backup_hold = (uint8_t)(on != 0); }
void app_backup_restored(void){ ui_ev_push(UIEV_LOAD_FLASH, 0u, 0, 0u); }

/* ---------------------------------------------------------- Sequencer Engine --- */
static int cond_passes(uint8_t cond, uint8_t bar_cnt)
{
    uint32_t r = seq_rng * 1664525u + 1013904223u;
    seq_rng = r;
    uint32_t pct = (r >> 16) % 100u;
    switch (cond) {
    case COND_100: return 1;
    case COND_90:  return pct < 90u;
    case COND_75:  return pct < 75u;
    case COND_50:  return pct < 50u;
    case COND_25:  return pct < 25u;
    case COND_10:  return pct < 10u;
    case COND_1_2: return (bar_cnt & 1u) == 0u;
    case COND_2_2: return (bar_cnt & 1u) == 1u;
    case COND_1_4: return (bar_cnt & 3u) == 0u;
    case COND_2_4: return (bar_cnt & 3u) == 1u;
    case COND_3_4: return (bar_cnt & 3u) == 2u;
    case COND_4_4: return (bar_cnt & 3u) == 3u;
    case COND_FILL:  return (plat_buttons() & (1u << B_REC)) != 0u;
    case COND_NFILL: return (plat_buttons() & (1u << B_REC)) == 0u;
    default: return 1;
    }
}

static void apply_bus_plocks(fx_cfg_t *fx, uint8_t lane, uint8_t step)
{
    int8_t v;
    if (lane == BUS_FX1) {
        if (plock_get(&pat, lane, step, PL_FX1_K1, &v)) fx->fx1_k[0] = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_FX1_K2, &v)) fx->fx1_k[1] = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_FX1_K3, &v)) fx->fx1_k[2] = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_FX1_K4, &v)) fx->fx1_k[3] = (uint8_t)v;
    } else if (lane == BUS_FX2) {
        if (plock_get(&pat, lane, step, PL_FX2_K1, &v)) fx->fx2_k[0] = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_FX2_K2, &v)) fx->fx2_k[1] = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_FX2_K3, &v)) fx->fx2_k[2] = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_FX2_K4, &v)) fx->fx2_k[3] = (uint8_t)v;
    } else if (lane == BUS_MASTER) {
        if (plock_get(&pat, lane, step, PL_MST_DRIVE, &v))  fx->mst_drive  = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_MST_THRESH, &v)) fx->mst_thresh = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_MST_REL, &v))    fx->mst_rel    = (uint8_t)v;
        if (plock_get(&pat, lane, step, PL_MST_MIX, &v))    fx->mst_mix    = (uint8_t)v;
    }
}

static void seq_fire_step(void)
{
    int l;
    dbg_steps_in_blk++;
    /* Queued pattern change on bar boundary (every 16 steps) */
    if (queued_pat >= 0 && (seq_tick_cnt & 15u) == 0u) {
        cur_pat_idx = (uint8_t)queued_pat;
        queued_pat = -1;
        flare_load_factory(&pat, cur_pat_idx);
        voice_sync_kit(&pat);
    }

    for (l = 0; l < N_TRACKS; l++) {
        uint8_t len = pat.trk[l].seq_len;
        if (len < 1u) len = 1u;
        if (len > MAX_STEPS) len = MAX_STEPS;
        uint8_t div = pat.trk[l].clk_div;
        int advance = 1;
        if (div == DIV_1_2) advance = ((seq_tick_cnt & 1u) == 0u);
        else if (div == DIV_1_4) advance = ((seq_tick_cnt & 3u) == 0u);
        if (!advance) continue;

        uint8_t st_idx = trk_step[l] % len;
        const step_t *st = &pat.steps[l][st_idx];
        if (st->flags & SF_TRIG) {
            uint8_t cond = st->cond_micro & 0x0Fu;
            if (cond_passes(cond, trk_bar_cnt[l])) {
                float note = st->note > 0 ? (float)st->note : (float)pat.trk[l].base_note;
                float vel = (float)st->vel * (1.0f / 127.0f);
                if (st->flags & SF_ACCENT) vel = vel * 1.25f > 1.0f ? 1.0f : vel * 1.25f;
                voice_trigger(l, &pat, note, vel, (int)st_idx);
            }
        }
        uint8_t next = (uint8_t)(st_idx + 1u);
        if (next >= len) { next = 0u; trk_bar_cnt[l]++; }
        trk_step[l] = next;
    }

    /* Advance FX1 / FX2 / MASTER P-Lock lanes */
    for (l = 0; l < 3; l++) {
        uint8_t lane = (uint8_t)(BUS_FX1 + l);
        uint8_t len = pat.bus_len[l];
        if (len < 1u) len = 16u;
        trk_step[lane] = (uint8_t)((trk_step[lane] + 1u) % len);
    }
    seq_tick_cnt++;
}

static void seq_tick_block(uint32_t n)
{
    if (!seq_running) return;
    if (seq_fire_now) {
        seq_fire_now = 0u;
        seq_phase = 0.0f;
        seq_fire_step();
    }
    /* 16th-note step duration in samples */
    float bpm = (float)(glo.tempo_bpm >= 40u ? glo.tempo_bpm : 120u);
    float base_step = (44100.0f * 15.0f) / bpm;
    /* Swing shifts odd 16th notes */
    float sw = (float)glo.swing * 0.01f; /* 0.50 .. 0.75 */
    float step_len = (seq_tick_cnt & 1u) ? (base_step * 2.0f * (1.0f - sw)) : (base_step * 2.0f * sw);
    if (step_len < 600.0f) step_len = 600.0f;
    seq_phase += (float)n;
    if (seq_phase >= step_len) {
        seq_phase -= step_len;
        if (seq_phase >= step_len) seq_phase = 0.0f;
        seq_fire_step();
    }
}

/* ---------------------------------------------------------- Core 2 FX + Offloaded Tracks Job --- */
static void core2_fx_job(uint32_t slot)
{
    uint32_t t0 = plat_ticks24();
    uint32_t s = slot & 1u;
    uint32_t fn = fx_n_snap[s];
    if (fn > 0u) {
        fx_process_block(&fx_snap[s], fx_bpm_snap[s],
                         buf_dry_l[s], buf_dry_r[s],
                         buf_sa_l[s],  buf_sa_r[s],
                         buf_sb_l[s],  buf_sb_r[s],
                         buf_sc[s],
                         buf_out_l[s], buf_out_r[s], fn);
    }
    fx_only_ticks = plat_ticks24() - t0;
    if (c2_trk_mask && c2_v_n > 0u) {
        voice_render_mask(&pat, c2_trk_mask, c2_sel_trk, c2_vtmp,
                          c2_dry_l, c2_dry_r,
                          c2_sa_l,  c2_sa_r,
                          c2_sb_l,  c2_sb_r,
                          c2_sc, c2_v_n);
    }
    fx_job_ticks = plat_ticks24() - t0;
}

static void drain_ui_events(void)
{
    while (ui_ev_rd != ui_ev_wr) {
        uint32_t idx = ui_ev_rd & (UI_EV_Q_LEN - 1u);
        ui_ev_t ev;
        ev.kind = ui_ev_q[idx].kind;
        ev.trk  = ui_ev_q[idx].trk;
        ev.note = ui_ev_q[idx].note;
        ev.vel  = ui_ev_q[idx].vel;
        __asm__ volatile("" ::: "memory");
        ui_ev_rd++;
        switch (ev.kind) {
        case UIEV_TRIG:
            voice_trigger((int)ev.trk, &pat, (float)ev.note, (float)ev.vel * (1.0f / 127.0f), -1);
            break;
        case UIEV_NOTE_OFF:
            voice_note_off((int)ev.trk);
            break;
        case UIEV_SYNC_KIT:
            voice_sync_kit(&pat);
            break;
        case UIEV_LOAD_FACTORY:
            flare_load_factory(&pat, ev.trk);
            voice_sync_kit(&pat);
            break;
        case UIEV_LOAD_FLASH:
            load_from_flash();
            voice_sync_kit(&pat);
            break;
        case UIEV_PLAY_START:
            memset(trk_step, 0, sizeof(trk_step));
            memset(trk_bar_cnt, 0, sizeof(trk_bar_cnt));
            seq_tick_cnt = 0u;
            seq_phase = 0.0f;
            seq_fire_now = 1u;
            seq_running = 1u;
            break;
        case UIEV_PANIC:
            seq_running = 0u;
            seq_fire_now = 0u;
            voice_panic();
            fx_reset();
            memset(buf_dry_l, 0, sizeof(buf_dry_l));
            memset(buf_dry_r, 0, sizeof(buf_dry_r));
            memset(buf_sa_l,  0, sizeof(buf_sa_l));
            memset(buf_sa_r,  0, sizeof(buf_sa_r));
            memset(buf_sb_l,  0, sizeof(buf_sb_l));
            memset(buf_sb_r,  0, sizeof(buf_sb_r));
            memset(buf_sc,    0, sizeof(buf_sc));
            memset(buf_out_l, 0, sizeof(buf_out_l));
            memset(buf_out_r, 0, sizeof(buf_out_r));
            fx_n_snap[0] = fx_n_snap[1] = 0u;
            break;
        default:
            break;
        }
    }
}

static void poll_midi_in(void)
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint8_t st = (uint8_t)(pkt & 0xFFu);
        uint8_t d1 = (uint8_t)((pkt >> 8) & 0xFFu);
        uint8_t d2 = (uint8_t)((pkt >> 16) & 0xFFu);
        (void)port;
        if (st == 0xFAu) { /* MIDI Start */
            memset(trk_step, 0, sizeof(trk_step));
            memset(trk_bar_cnt, 0, sizeof(trk_bar_cnt));
            seq_tick_cnt = 0u; seq_phase = 0.0f; seq_fire_now = 1u; seq_running = 1u;
        } else if (st == 0xFCu) { /* MIDI Stop */
            seq_running = 0u;
        } else if (st == 0xFBu) { /* MIDI Continue */
            seq_running = 1u;
        } else if ((st & 0xF0u) == 0x90u && d2 > 0u) {
            uint8_t ch = (uint8_t)(st & 0x0Fu);
            int target = (glo.midi_ch == 0u) ? (int)(ch < N_TRACKS ? ch : last_trk) : (int)last_trk;
            if (glo.midi_ch == 0u || ch == (uint8_t)(glo.midi_ch - 1u)) {
                voice_trigger(target, &pat, (float)d1, (float)d2 * (1.0f / 127.0f), -1);
            }
        }
    }
}

void app_init(void)
{
    memset(&glo, 0, sizeof(glo));
    memset(buf_dry_l, 0, sizeof(buf_dry_l));
    memset(buf_dry_r, 0, sizeof(buf_dry_r));
    memset(buf_sa_l,  0, sizeof(buf_sa_l));
    memset(buf_sa_r,  0, sizeof(buf_sa_r));
    memset(buf_sb_l,  0, sizeof(buf_sb_l));
    memset(buf_sb_r,  0, sizeof(buf_sb_r));
    memset(buf_sc,    0, sizeof(buf_sc));
    memset(buf_out_l, 0, sizeof(buf_out_l));
    memset(buf_out_r, 0, sizeof(buf_out_r));
    fx_n_snap[0] = fx_n_snap[1] = 0u;
    ui_ev_rd = ui_ev_wr = 0u;
    glo.tempo_bpm = 124u;
    glo.swing = 50u;
    flare_load_factory(&pat, 0);
    voice_init();
    fx_init();
    load_from_flash();
    voice_sync_kit(&pat);
    fx_snap[0] = fx_snap[1] = pat.fx;
    fx_bpm_snap[0] = fx_bpm_snap[1] = glo.tempo_bpm;
    fx_two_cores = (plat_cpu2_set(1) == 0) ? 1u : 0u;
    boot_ms = plat_ms();
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, t0, tv, prev = fx_cur ^ 1u;
    float gain = (float)master_q12 * (1.0f / 4096.0f);
    int handed = 0;
    int prev_valid;
    if (n > 256u) n = 256u;

    t0 = plat_ticks24();
    /* 1. Drain UI triggers / kit switches / panics & advance sequencer BEFORE launching Core 2 */
    drain_ui_events();
    poll_midi_in();
    if (backup_hold) {
        for (i = 0; i < n; i++) { lr[2 * i] = 0; lr[2 * i + 1] = 0; }
        return;
    }

    dbg_steps_in_blk = 0u;
    seq_tick_block(n);
    if (dbg_steps_in_blk > dbg_max_steps_blk) dbg_max_steps_blk = dbg_steps_in_blk;
    voice_sync_kit(&pat);

    prev_valid = (fx_n_snap[prev] == n);
    c2_trk_mask = 0u;
    c2_sel_trk  = (int)last_trk;
    c2_v_n      = n;

    /* 2. Plan Core 2 offload (FX(prev) + heaviest active tracks) and launch Core 2 in parallel! */
    if (fx_two_cores && plat_cpu2_on()) {
        c2_trk_mask = voice_plan_core2_mask(&pat, prof_fx_only_q8 >> 8);
        if (prev_valid || c2_trk_mask) {
            handed = plat_cpu2_run(core2_fx_job, prev);
            if (!handed) c2_trk_mask = 0u;
        }
    }

    /* 3. Core 1 renders its remaining tracks (~c2_trk_mask) in parallel with Core 2 */
    voice_render_mask(&pat, (uint8_t)(~c2_trk_mask), (int)last_trk, c1_vtmp,
                      buf_dry_l[fx_cur], buf_dry_r[fx_cur],
                      buf_sa_l[fx_cur],  buf_sa_r[fx_cur],
                      buf_sb_l[fx_cur],  buf_sb_r[fx_cur],
                      buf_sc[fx_cur], n);
    tv = plat_ticks24() - t0;

    /* 4. Wait for Core 2 (or run locally on Core 1 if Core 2 wasn't running / dropped job) */
    if (handed) {
        if (plat_cpu2_wait() != 0) {
            core2_fx_job(prev);
            tv = plat_ticks24() - t0;
        }
    } else if (prev_valid) {
        core2_fx_job(prev);
        tv = plat_ticks24() - t0;
    }

    /* 5. Sum Core 2's offloaded tracks into current slot (fast linear pass) */
    if (c2_trk_mask) {
        float *dl = buf_dry_l[fx_cur], *dr = buf_dry_r[fx_cur];
        float *al = buf_sa_l[fx_cur],  *ar = buf_sa_r[fx_cur];
        float *bl = buf_sb_l[fx_cur],  *br = buf_sb_r[fx_cur];
        float *sc = buf_sc[fx_cur];
        for (i = 0; i < n; i++) {
            dl[i] += c2_dry_l[i]; dr[i] += c2_dry_r[i];
            al[i] += c2_sa_l[i];  ar[i] += c2_sa_r[i];
            bl[i] += c2_sb_l[i];  br[i] += c2_sb_r[i];
            sc[i] += c2_sc[i];
        }
    }

    /* Snapshot FX/Master config (with any active FX1/FX2/Master lane P-locks) for next block */
    fx_snap[fx_cur] = pat.fx;
    if (seq_running) {
        apply_bus_plocks(&fx_snap[fx_cur], BUS_FX1,    trk_step[BUS_FX1]);
        apply_bus_plocks(&fx_snap[fx_cur], BUS_FX2,    trk_step[BUS_FX2]);
        apply_bus_plocks(&fx_snap[fx_cur], BUS_MASTER, trk_step[BUS_MASTER]);
    }
    fx_bpm_snap[fx_cur] = glo.tempo_bpm;
    fx_n_snap[fx_cur]   = n;

    /* 6. Commit previous block's completed FX + Master output to I2S/USB DMA */
    if (prev_valid) {
        for (i = 0; i < n; i++) {
            float l = buf_out_l[prev][i] * gain;
            float r = buf_out_r[prev][i] * gain;
            if (!(l == l)) { l = 0.0f; dbg_nan_cnt++; } else if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
            if (!(r == r)) { r = 0.0f; dbg_nan_cnt++; } else if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;
            lr[2 * i]     = (int32_t)(l * 8000000.0f);
            lr[2 * i + 1] = (int32_t)(r * 8000000.0f);
        }
    } else {
        for (i = 0; i < n; i++) { lr[2 * i] = 0; lr[2 * i + 1] = 0; }
    }
    fx_cur ^= 1u;

    /* Performance telemetry for GLO PERF strip */
    {
        uint32_t budget = (uint32_t)((float)n * (float)PLAT_TICKS_PER_US * (1000000.0f / 44100.0f));
        if (budget) {
            uint32_t v_q8  = (uint32_t)((float)tv * 25600.0f / (float)budget);
            uint32_t f_q8  = (uint32_t)((float)fx_job_ticks * 25600.0f / (float)budget);
            uint32_t fo_q8 = (uint32_t)((float)fx_only_ticks * 25600.0f / (float)budget);
            prof_voice_q8   = (prof_voice_q8 * 15u + v_q8) >> 4;
            prof_fx_q8      = (prof_fx_q8    * 15u + f_q8) >> 4;
            prof_fx_only_q8 = (prof_fx_only_q8 * 15u + fo_q8) >> 4;
            uint32_t pct = (v_q8 > f_q8 ? v_q8 : f_q8) >> 8;
            if (pct > prof_peak_pct) prof_peak_pct = pct;
            if (pct >= 100u) prof_late++;
        }
    }
}

void app_panic(void)
{
    seq_running = 0u;
    seq_fire_now = 0u;
    ui_ev_push(UIEV_PANIC, 0u, 0, 0u);
}

void app_say(const char *a, const char *b) { (void)a; (void)b; }

/* ---------------------------------------------------------- Boot Splash --- */
static void draw_flare_logo(void)
{
    int32_t ox = (240 - FLARE_LOGO_W) / 2;
    int32_t oy = 8;
    int32_t x = 0, y = 0;
    uint32_t i;
    int bit = 0;
    for (i = 0; i < (uint32_t)sizeof(flare_logo_rle); i++) {
        uint8_t cnt = flare_logo_rle[i];
        while (cnt--) {
            if (bit) cv_pset(ox + x, oy + y, FL_ORANGE);
            if (++x >= FLARE_LOGO_W) { x = 0; y++; }
        }
        bit ^= 1;
    }
    cv_text((240 - text_w(&FONT_M, "FLARE")) / 2, 206, &FONT_M, "FLARE", FL_ORANGE);
}

void app_splash(void)
{
    cv_begin(240, 240, C_BLACK);
    draw_flare_logo();
    cv_blit(0, 0);
}

void app_ui_init(void)
{
    prev_keys = plat_keys();
    prev_btns = plat_buttons();
}

/* ---------------------------------------------------------- Input Handling --- */
static int find_white_idx(uint32_t k)
{
    int i;
    for (i = 0; i < 16; i++) if (WHITE_KEYS[i] == k) return i;
    return -1;
}

static int find_black_idx(uint32_t k)
{
    int i;
    for (i = 0; i < 11; i++) if (BLACK_KEYS[i] == k) return i;
    return -1;
}

static uint8_t active_lane_len(uint8_t lane)
{
    if (lane < N_TRACKS) return pat.trk[lane].seq_len;
    return pat.bus_len[lane - BUS_FX1];
}

static void clamp_step_page(void)
{
    uint8_t len = active_lane_len(sel_bus);
    uint8_t max_pg = (uint8_t)((len > 0u ? (len - 1u) : 0u) >> 4);
    if (step_page > max_pg) step_page = max_pg;
}

/* Helper to adjust either base value OR P-Lock value if a white step key is held! */
static void edit_u8_lockable(uint8_t lane, uint8_t pl_id, uint8_t *base, int32_t delta, int32_t lo, int32_t hi)
{
    if (held_step >= 0 && pl_id != PL_NONE) {
        int8_t cur;
        if (!plock_get(&pat, lane, (uint8_t)held_step, pl_id, &cur))
            cur = (int8_t)(*base);
        int32_t nv = clamp((int32_t)cur + delta, lo, hi);
        plock_set(&pat, lane, (uint8_t)held_step, pl_id, (int8_t)nv);
        pat.steps[lane][held_step].flags |= SF_TRIG;
        held_step_plocked = 1u;
        dirty = 1u;
    } else {
        int32_t nv = clamp((int32_t)(*base) + delta, lo, hi);
        if (nv != (int32_t)(*base)) { *base = (uint8_t)nv; dirty = 1u; }
    }
}

static void edit_s8_lockable(uint8_t lane, uint8_t pl_id, int8_t *base, int32_t delta, int32_t lo, int32_t hi)
{
    if (held_step >= 0 && pl_id != PL_NONE) {
        int8_t cur;
        if (!plock_get(&pat, lane, (uint8_t)held_step, pl_id, &cur))
            cur = *base;
        int32_t nv = clamp((int32_t)cur + delta, lo, hi);
        plock_set(&pat, lane, (uint8_t)held_step, pl_id, (int8_t)nv);
        pat.steps[lane][held_step].flags |= SF_TRIG;
        held_step_plocked = 1u;
        dirty = 1u;
    } else {
        int32_t nv = clamp((int32_t)(*base) + delta, lo, hi);
        if (nv != (int32_t)(*base)) { *base = (int8_t)nv; dirty = 1u; }
    }
}

/* Alphabetical GLO menu rows (11 rows, exact Crescent PERF strip fit!) */
enum {
    GLO_CLOCK = 0,
    GLO_LARGE_UI,
    GLO_MIDI_CH,
    GLO_PANIC,
    GLO_PERF,
    GLO_SWING,
    GLO_TEMPO,
    GLO_VISUALS,
    N_GLO
};
static const char *const GLO_NAMES[N_GLO] = {
    "CLOCK", "LARGE UI", "MIDI CH", "PANIC", "PERF", "SWING", "TEMPO", "VISUALS"
};

static int32_t knob_val_s8(uint8_t lane, uint8_t pl_id, int8_t base);

static void show_tune_toast(int32_t st)
{
    char msg[16];
    str_set(msg, "TUNE ");
    fmt_signed(st, "st", msg + 5);
    show_toast(msg);
}

static void handle_encoders(void)
{
    int32_t e_sel = plat_enc(EN_SELECT);
    int32_t e_alg = plat_enc(EN_ALGO);
    int32_t e_pre = plat_enc(EN_PRESET);
    int32_t e_k[4];
    int i;
    for (i = 0; i < 4; i++) e_k[i] = plat_enc(EN_K1 + i);

    track_cfg_t *tc = &pat.trk[last_trk];

    /* PRESET encoder: Pattern on HOME/SAVE, GLO scroll on GLO, Tempo on SEQ, Track Tune on EDIT/ENV/FLT/TFX/LFO */
    if (e_pre != 0) {
        if (screen == SCR_GLO) {
            glo_sel = (uint8_t)clamp((int32_t)glo_sel + e_pre, 0, N_GLO - 1);
        } else if (screen == SCR_SAVE) {
            save_sel = (uint8_t)clamp((int32_t)save_sel + e_pre, 0, N_FACTORY_PATS - 1);
        } else if (screen == SCR_HOME) {
            int32_t np = clamp((int32_t)(queued_pat >= 0 ? queued_pat : cur_pat_idx) + e_pre, 0, N_FACTORY_PATS - 1);
            if (seq_running) {
                queued_pat = (int8_t)np;
            } else if ((uint8_t)np != cur_pat_idx) {
                cur_pat_idx = (uint8_t)np;
                ui_ev_push(UIEV_LOAD_FACTORY, cur_pat_idx, 0, 0u);
                dirty = 0u;
            }
            dismiss_hot_list();
        } else if (screen == SCR_SEQ || (screen == SCR_FX && sel_bus == BUS_MASTER)) {
            glo.tempo_bpm = (uint16_t)clamp((int32_t)glo.tempo_bpm + e_pre, 40, 240);
            dismiss_hot_list();
        } else if (screen == SCR_FX) {
            if (sel_bus == BUS_FX1) pat.fx.fx1_ret = (uint8_t)clamp((int32_t)pat.fx.fx1_ret + e_pre * 2, 0, 100);
            else if (sel_bus == BUS_FX2) pat.fx.fx2_ret = (uint8_t)clamp((int32_t)pat.fx.fx2_ret + e_pre * 2, 0, 100);
            dirty = 1u;
            dismiss_hot_list();
        } else {
            /* EDIT / ENV / FLT / TFX / LFO / CHRO: Track Tune (-24..+24 st, lockable when holding a step!) */
            dismiss_hot_list();
            edit_s8_lockable(last_trk, PL_TUNE, &tc->tune, e_pre, -24, 24);
            show_tune_toast(knob_val_s8(last_trk, PL_TUNE, tc->tune));
        }
    }

    if (e_k[0] || e_k[1] || e_k[2] || e_k[3]) dismiss_hot_list();

    if (screen == SCR_HOME) {
        if (e_sel != 0) {
            tc->machine = (uint8_t)((tc->machine + N_MCH + (e_sel > 0 ? 1 : -1)) % N_MCH);
            ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
            touch_hot_list(HL_MCH);
            dirty = 1u;
        }
        if (e_alg != 0) {
            dismiss_hot_list();
            edit_s8_lockable(last_trk, PL_TUNE, &tc->tune, e_alg, -24, 24);
            show_tune_toast(knob_val_s8(last_trk, PL_TUNE, tc->tune));
        }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_LEVEL,  &tc->level,  e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_s8_lockable(last_trk, PL_PAN,    &tc->pan,    e_k[1] * 2, -50, 50);
        if (e_k[2]) edit_u8_lockable(last_trk, PL_SEND_A, &tc->send_a, e_k[2] * 2, 0, 100);
        if (e_k[3]) edit_u8_lockable(last_trk, PL_SEND_B, &tc->send_b, e_k[3] * 2, 0, 100);
    } else if (screen == SCR_EDIT) {
        if (e_sel != 0) {
            tc->machine = (uint8_t)((tc->machine + N_MCH + (e_sel > 0 ? 1 : -1)) % N_MCH);
            ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
            touch_hot_list(HL_MCH);
            dirty = 1u;
        }
        if (e_alg != 0) {
            if (tc->machine == MCH_SAMPLE) {
                int32_t ns = (int32_t)(g_sbank.count ? g_sbank.count : 12u);
                uint8_t v = (uint8_t)((tc->sub + ns + (e_alg > 0 ? 1 : -1)) % ns);
                if (held_step >= 0) {
                    plock_set(&pat, last_trk, (uint8_t)held_step, PL_SUB, (int8_t)v);
                    held_step_plocked = 1u;
                } else {
                    tc->sub = v;
                }
                touch_hot_list(HL_SAMPLE);
                dirty = 1u;
            } else if (tc->machine == MCH_RINGY) {
                tc->sub = (uint8_t)((tc->sub + 4u + (e_alg > 0 ? 1 : -1)) % 4u);
                ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
                touch_hot_list(HL_RINGY_SUB);
                dirty = 1u;
            } else if (tc->machine == MCH_RAINS || tc->machine == MCH_DRYAD || tc->machine == MCH_TRYAD) {
                tc->sub = (uint8_t)((tc->sub + 5u + (e_alg > 0 ? 1u : 4u)) % 5u);
                touch_hot_list(HL_BODY_SUB);
                dirty = 1u;
            } else {
                dismiss_hot_list();
                edit_u8_lockable(last_trk, PL_DECAY, &tc->decay, e_alg * 2, 0, 100);
            }
        }
        for (i = 0; i < 4; i++) {
            if (e_k[i]) edit_u8_lockable(last_trk, (uint8_t)(PL_K1 + i), &tc->k[i], e_k[i] * 2, 0, 100);
        }
    } else if (screen == SCR_ENV) {
        if (e_sel != 0) {
            tc->env_mode = (uint8_t)((tc->env_mode + N_EMODE + (e_sel > 0 ? 1 : -1)) % N_EMODE);
            touch_hot_list(HL_EMODE);
            dirty = 1u;
        }
        if (e_alg != 0) {
            dismiss_hot_list();
            tc->env_curve = (uint8_t)clamp((int32_t)tc->env_curve + e_alg * 3, 0, 100);
            dirty = 1u;
        }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_ATK,   &tc->atk,   e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_u8_lockable(last_trk, PL_HOLD,  &tc->hold,  e_k[1] * 2, 0, 100);
        if (e_k[2]) edit_u8_lockable(last_trk, PL_DECAY, &tc->decay, e_k[2] * 2, 0, 100);
        if (e_k[3]) { tc->choke = (uint8_t)clamp((int32_t)tc->choke + (e_k[3] > 0 ? 1 : -1), 0, 2); dirty = 1u; }
    } else if (screen == SCR_FLT) {
        if (e_sel != 0) {
            tc->flt_type = (uint8_t)((tc->flt_type + N_FLT + (e_sel > 0 ? 1 : -1)) % N_FLT);
            touch_hot_list(HL_FLT);
            dirty = 1u;
        }
        if (e_alg != 0) {
            dismiss_hot_list();
            tc->flt_keytrk = (uint8_t)clamp((int32_t)tc->flt_keytrk + e_alg * 3, 0, 100);
            dirty = 1u;
        }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_CUTOFF,  &tc->cutoff,  e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_u8_lockable(last_trk, PL_RESO,    &tc->reso,    e_k[1] * 2, 0, 100);
        if (e_k[2]) edit_u8_lockable(last_trk, PL_FLT_ENV, &tc->flt_env, e_k[2] * 2, 0, 100);
        if (e_k[3]) edit_u8_lockable(last_trk, PL_FLT_DEC, &tc->flt_dec, e_k[3] * 2, 0, 100);
    } else if (screen == SCR_TFX) {
        if (e_sel != 0) {
            tc->bark_mode = (uint8_t)((tc->bark_mode + N_BARK + (e_sel > 0 ? 1 : -1)) % N_BARK);
            touch_hot_list(HL_BARK);
            dirty = 1u;
        }
        if (e_alg != 0) {
            dismiss_hot_list();
            edit_u8_lockable(last_trk, PL_BARK_RM, &tc->bark_rm_mix, e_alg * 2, 0, 100);
        }
        if (!tfx_page) {
            if (e_k[0]) edit_u8_lockable(last_trk, PL_DRIVE,     &tc->drive,      e_k[0] * 2, 0, 100);
            if (e_k[1]) edit_u8_lockable(last_trk, PL_BARK_LVL,  &tc->bark_level, e_k[1] * 2, 0, 100);
            if (e_k[2]) edit_u8_lockable(last_trk, PL_BARK_BIAS, &tc->bark_bias,  e_k[2] * 2, 0, 100);
            if (e_k[3]) edit_u8_lockable(last_trk, PL_BARK_TONE, &tc->bark_tone,  e_k[3] * 2, 0, 100);
        } else {
            if (e_k[0]) { tc->bark_rm_freq = (uint8_t)clamp((int32_t)tc->bark_rm_freq + e_k[0] * 2, 0, 100); dirty = 1u; }
            if (e_k[1]) { tc->bark_rm_wave = (uint8_t)clamp((int32_t)tc->bark_rm_wave + e_k[1] * 3, 0, 100); dirty = 1u; }
            if (e_k[2]) { tc->bark_flags ^= 1u; dirty = 1u; }
            if (e_k[3]) edit_u8_lockable(last_trk, PL_BARK_RM, &tc->bark_rm_mix, e_k[3] * 2, 0, 100);
        }
    } else if (screen == SCR_LFO) {
        if (e_sel != 0) { tc->lfo_dest = (uint8_t)((tc->lfo_dest + N_LDEST + (e_sel > 0 ? 1 : -1)) % N_LDEST); touch_hot_list(HL_LFO_DEST); dirty = 1u; }
        if (e_alg != 0) { tc->lfo_wave = (uint8_t)((tc->lfo_wave + N_LW + (e_alg > 0 ? 1 : -1)) % N_LW); touch_hot_list(HL_LFO_WAVE); dirty = 1u; }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_LFO_RATE,  &tc->lfo_rate,  e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_s8_lockable(last_trk, PL_LFO_DEPTH, &tc->lfo_depth, e_k[1] * 3, -100, 100);
        if (e_k[2]) { tc->lfo_dest = (uint8_t)((tc->lfo_dest + N_LDEST + (e_k[2] > 0 ? 1 : -1)) % N_LDEST); dirty = 1u; }
        if (e_k[3]) { tc->lfo_mode = (uint8_t)((tc->lfo_mode + N_LMODE + (e_k[3] > 0 ? 1 : -1)) % N_LMODE); dirty = 1u; }
    } else if (screen == SCR_SEQ) {
        if (e_sel != 0) {
            if (sel_bus < N_TRACKS) {
                int32_t nl = clamp((int32_t)pat.trk[sel_bus].seq_len + e_sel, 1, (int32_t)MAX_STEPS);
                pat.trk[sel_bus].seq_len = (uint8_t)nl;
            } else {
                int32_t nl = clamp((int32_t)pat.bus_len[sel_bus - BUS_FX1] + e_sel, 1, (int32_t)MAX_STEPS);
                pat.bus_len[sel_bus - BUS_FX1] = (uint8_t)nl;
            }
            clamp_step_page();
            dirty = 1u;
        }
        if (e_alg != 0 && sel_bus < N_TRACKS) {
            pat.trk[sel_bus].clk_div = (uint8_t)clamp((int32_t)pat.trk[sel_bus].clk_div + (e_alg > 0 ? 1 : -1), 0, N_DIV - 1);
            dirty = 1u;
        }
        if (held_step >= 0) {
            step_t *st = &pat.steps[sel_bus][held_step];
            if (e_k[0]) {
                int32_t c = clamp((int32_t)(st->cond_micro & 0x0Fu) + (e_k[0] > 0 ? 1 : -1), 0, N_COND - 1);
                st->cond_micro = (uint8_t)((st->cond_micro & 0xF0u) | (uint8_t)c);
                held_step_plocked = 1u; dirty = 1u;
            }
            if (e_k[1]) {
                int32_t m = clamp((int32_t)(st->cond_micro >> 4) + e_k[1], 0, 14);
                st->cond_micro = (uint8_t)((st->cond_micro & 0x0Fu) | ((uint8_t)m << 4));
                held_step_plocked = 1u; dirty = 1u;
            }
            if (e_k[2]) {
                int32_t rt = clamp((int32_t)((st->flags & SF_RETRIG_MASK) >> SF_RETRIG_SHIFT) + (e_k[2] > 0 ? 1 : -1), 0, 3);
                st->flags = (uint8_t)((st->flags & ~SF_RETRIG_MASK) | ((uint8_t)rt << SF_RETRIG_SHIFT));
                held_step_plocked = 1u; dirty = 1u;
            }
            if (e_k[3]) {
                st->vel = (uint8_t)clamp((int32_t)st->vel + e_k[3] * 3, 1, 127);
                held_step_plocked = 1u; dirty = 1u;
            }
        }
    } else if (screen == SCR_FX) {
        if (sel_bus == BUS_FX2) {
            if (e_sel != 0) { pat.fx.fx2_algo = (uint8_t)((pat.fx.fx2_algo + N_FXB + (e_sel > 0 ? 1 : -1)) % N_FXB); touch_hot_list(HL_FX2); dirty = 1u; }
            if (e_alg != 0) { dismiss_hot_list(); pat.fx.fx2_ret  = (uint8_t)clamp((int32_t)pat.fx.fx2_ret + e_alg * 2, 0, 100); dirty = 1u; }
            for (i = 0; i < 4; i++)
                if (e_k[i]) edit_u8_lockable(BUS_FX2, (uint8_t)(PL_FX2_K1 + i), &pat.fx.fx2_k[i], e_k[i] * 2, 0, 100);
        } else if (sel_bus == BUS_MASTER) {
            if (e_sel != 0) { pat.fx.mst_sc_src   = (uint8_t)((pat.fx.mst_sc_src + N_SC + (e_sel > 0 ? 1 : -1)) % N_SC); touch_hot_list(HL_SC); dirty = 1u; }
            if (e_alg != 0) { pat.fx.mst_drv_type = (uint8_t)((pat.fx.mst_drv_type + N_MDRV + (e_alg > 0 ? 1 : -1)) % N_MDRV); touch_hot_list(HL_MDRV); dirty = 1u; }
            if (e_k[0]) edit_u8_lockable(BUS_MASTER, PL_MST_DRIVE,  &pat.fx.mst_drive,  e_k[0] * 2, 0, 100);
            if (e_k[1]) edit_u8_lockable(BUS_MASTER, PL_MST_THRESH, &pat.fx.mst_thresh, e_k[1] * 2, 0, 100);
            if (e_k[2]) edit_u8_lockable(BUS_MASTER, PL_MST_REL,    &pat.fx.mst_rel,    e_k[2] * 2, 0, 100);
            if (e_k[3]) edit_u8_lockable(BUS_MASTER, PL_MST_MIX,    &pat.fx.mst_mix,    e_k[3] * 2, 0, 100);
        } else {
            /* BUS_FX1 (Send A) */
            if (e_sel != 0) { pat.fx.fx1_algo = (uint8_t)((pat.fx.fx1_algo + N_FXA + (e_sel > 0 ? 1 : -1)) % N_FXA); fx1_page = 0u; touch_hot_list(HL_FX1); dirty = 1u; }
            if (e_alg != 0) {
                if (pat.fx.fx1_algo == FXA_SAP || pat.fx.fx1_algo == FXA_TRYAD) {
                    pat.fx.fx1_sub = (uint8_t)((pat.fx.fx1_sub + 5u + (e_alg > 0 ? 1u : 4u)) % 5u);
                    touch_hot_list(HL_FX1_SUB);
                } else if (pat.fx.fx1_algo == FXA_CLOUDY) {
                    pat.fx.fx1_sub ^= 1u;
                    touch_hot_list(HL_FX1_SUB);
                } else if (pat.fx.fx1_algo == FXA_BEADY) {
                    pat.fx.fx1_sub = (uint8_t)((pat.fx.fx1_sub + 3u + (e_alg > 0 ? 1u : 2u)) % 3u);
                    touch_hot_list(HL_FX1_SUB);
                } else {
                    dismiss_hot_list();
                    pat.fx.fx1_ret = (uint8_t)clamp((int32_t)pat.fx.fx1_ret + e_alg * 2, 0, 100);
                }
                dirty = 1u;
            }
            if (pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page == 1u) {
                for (i = 0; i < 4; i++)
                    if (e_k[i]) { pat.fx.fx1_p2[i] = (uint8_t)clamp((int32_t)pat.fx.fx1_p2[i] + e_k[i] * 3, 0, 100); dirty = 1u; }
            } else {
                for (i = 0; i < 4; i++)
                    if (e_k[i]) edit_u8_lockable(BUS_FX1, (uint8_t)(PL_FX1_K1 + i), &pat.fx.fx1_k[i], e_k[i] * 2, 0, 100);
            }
        }
    } else if (screen == SCR_SAVE) {
        if (e_sel != 0) save_sel = (uint8_t)clamp((int32_t)save_sel + e_sel, 0, N_FACTORY_PATS - 1);
        if (e_alg != 0) save_act = (uint8_t)((save_act + 4u + (e_alg > 0 ? 1u : 3u)) % 4u);
    } else if (screen == SCR_GLO) {
        if (e_sel != 0) glo_sel = (uint8_t)clamp((int32_t)glo_sel + e_sel, 0, N_GLO - 1);
        int32_t d = e_k[3] ? e_k[3] : (e_k[0] ? e_k[0] : (e_k[1] ? e_k[1] : (e_k[2] ? e_k[2] : e_alg)));
        if (d != 0) {
            switch (glo_sel) {
            case GLO_CLOCK:    glo.clock_src = (uint8_t)((glo.clock_src + 3u + (d > 0 ? 1u : 2u)) % 3u); break;
            case GLO_LARGE_UI: glo.large_ui ^= 1u; break;
            case GLO_MIDI_CH:  glo.midi_ch = (uint8_t)((glo.midi_ch + 17u + (d > 0 ? 1u : 16u)) % 17u); break;
            case GLO_PANIC:    app_panic(); show_toast("PANIC"); break;
            case GLO_PERF:     prof_peak_pct = 0u; prof_late = 0u; break;
            case GLO_SWING:    glo.swing = (uint8_t)clamp((int32_t)glo.swing + d, 50, 75); break;
            case GLO_TEMPO:    glo.tempo_bpm = (uint16_t)clamp((int32_t)glo.tempo_bpm + d, 40, 240); break;
            case GLO_VISUALS:  glo.visuals ^= 1u; break;
            default: break;
            }
        }
    }
}

static void handle_inputs(void)
{
    uint32_t keys = plat_keys();
    uint32_t btns = plat_buttons();
    uint32_t k_rise = keys & ~prev_keys;
    uint32_t k_fall = prev_keys & ~keys;
    uint32_t b_rise = btns & ~prev_btns;
    uint32_t b_fall = prev_btns & ~btns;
    uint32_t now = plat_ms();
    uint32_t k;

    if (b_rise || k_rise) dismiss_hot_list();

    /* B_HOME: Go to HOME mixer; tap HOME again while on HOME to cycle PLAY -> SEL -> MUTE;
     * when holding a step key, tap HOME to clear that step's P-locks! */
    if (b_rise & (1u << B_HOME)) {
        if (held_step >= 0) {
            plock_clear_step(&pat, sel_bus, (uint8_t)held_step);
            held_step_plocked = 1u;
            show_toast("LOCK CLR");
        } else if (screen == SCR_HOME && !chro_mode) {
            kmode = (uint8_t)((kmode + 1u) % N_KMODE);
        } else {
            screen = SCR_HOME;
            chro_mode = 0u;
        }
    }
    if (b_rise & (1u << B_EDIT)) { screen = SCR_EDIT; chro_mode = 0u; }
    if (b_rise & (1u << B_ENV))  { screen = SCR_ENV;  chro_mode = 0u; }
    if (b_rise & (1u << B_SEL))  { screen = SCR_FLT;  chro_mode = 0u; }
    if (b_rise & (1u << B_LFO))  { screen = SCR_LFO;  chro_mode = 0u; }
    if (b_rise & (1u << B_SEQ))  { screen = SCR_SEQ;  chro_mode = 0u; }
    if (b_rise & (1u << B_GLO))  { screen = SCR_GLO;  chro_mode = 0u; }
    /* B_FX: Per-Track Insert FX (Crescent BARK); second tap toggles BARK P1 <-> P2 (Ring Mod) */
    if (b_rise & (1u << B_FX))   {
        if (screen == SCR_TFX) tfx_page ^= 1u;
        else { screen = SCR_TFX; tfx_page = 0u; }
        chro_mode = 0u;
    }

    /* B_ARP: toggle Chromatic 27-key keyboard (CHRO) on/off */
    if (b_rise & (1u << B_ARP)) {
        chro_mode ^= 1u;
        if (chro_mode) screen = SCR_CHRO;
        else if (screen == SCR_CHRO) screen = SCR_EDIT;
    }

    /* B_PLAY: Transport Start / Stop */
    if (b_rise & (1u << B_PLAY)) {
        if (seq_running) {
            seq_running = 0u;
            seq_fire_now = 0u;
        } else {
            ui_ev_push(UIEV_PLAY_START, 0u, 0, 0u);
        }
    }

    /* B_REC: Toggle Live Record */
    if (b_rise & (1u << B_REC)) live_rec ^= 1u;

    /* B_SAVE: tap opens SAVE screen; tap again on SAVE executes action; long-press quick-saves */
    if (b_rise & (1u << B_SAVE)) { save_hold_t0 = now; save_long_fired = 0u; }
    if ((btns & (1u << B_SAVE)) && !save_long_fired && (now - save_hold_t0) >= 600u) {
        save_long_fired = 1u;
        save_to_flash();
    }
    if ((b_fall & (1u << B_SAVE)) && !save_long_fired) {
        if (screen == SCR_SAVE) {
            if (save_act == 0u) { ui_ev_push(UIEV_LOAD_FLASH, 0u, 0, 0u); show_toast("LOADED"); }
            else if (save_act == 1u) { save_to_flash(); }
            else if (save_act == 2u) { cur_pat_idx = save_sel; ui_ev_push(UIEV_LOAD_FACTORY, cur_pat_idx, 0, 0u); show_toast("FACTORY"); }
            else {
                memset(pat.steps[sel_bus], 0, sizeof(pat.steps[sel_bus]));
                plock_clear_lane(&pat, sel_bus);
                dirty = 1u; show_toast("CLEARED");
            }
            screen = SCR_HOME;
        } else {
            screen = SCR_SAVE;
        }
        chro_mode = 0u;
    }

    /* OCT- / OCT+: page 1..8 (up to 128 steps) in Grid Mode, or octave shift in CHRO mode */
    if (b_rise & (1u << B_OCTDN)) {
        if (chro_mode) chro_oct = (int8_t)clamp((int32_t)chro_oct - 1, -3, 3);
        else if (step_page > 0u) step_page--;
    }
    if (b_rise & (1u << B_OCTUP)) {
        if (chro_mode) chro_oct = (int8_t)clamp((int32_t)chro_oct + 1, -3, 3);
        else {
            uint8_t len = active_lane_len(sel_bus);
            if (step_page < 7u) {
                step_page++;
                uint8_t need = (uint8_t)((step_page + 1u) * 16u);
                if (len < need) {
                    if (sel_bus < N_TRACKS) pat.trk[sel_bus].seq_len = need;
                    else pat.bus_len[sel_bus - BUS_FX1] = need;
                    dirty = 1u;
                }
            }
        }
    }

    /* 27-Key Handling */
    if (chro_mode) {
        for (k = 0; k < NKEYS; k++) {
            if (k_rise & (1u << k)) {
                int8_t note = (int8_t)clamp(53 + (int32_t)k + 12 * (int32_t)chro_oct, 12, 116);
                ui_ev_push(UIEV_TRIG, last_trk, note, 114u);
                if (live_rec && seq_running) {
                    uint8_t s = trk_step[last_trk] > 0u ? (uint8_t)(trk_step[last_trk] - 1u) : 0u;
                    step_put(&pat, last_trk, s, 108, note);
                    dirty = 1u;
                }
            }
            if (k_fall & (1u << k)) ui_ev_push(UIEV_NOTE_OFF, last_trk, 0, 0u);
        }
        held_step = -1;
    } else {
        /* Black keys = 8 Free Tracks + FX1 + FX2 + MASTER (Analog Rytm PLAY / SEL / MUTE) */
        for (k = 0; k < NKEYS; k++) {
            if (k_rise & (1u << k)) {
                int bi = find_black_idx(k);
                if (bi >= 0) {
                    if (kmode == KMODE_MUTE) {
                        if (bi < N_TRACKS) pat.trk[bi].muted ^= 1u;
                        else if (bi == BUS_FX1) pat.fx.fx1_muted ^= 1u;
                        else if (bi == BUS_FX2) pat.fx.fx2_muted ^= 1u;
                        else pat.fx.mst_bypass ^= 1u;
                    } else {
                        int same_bus = (sel_bus == (uint8_t)bi);
                        sel_bus = (uint8_t)bi;
                        if (bi < N_TRACKS) {
                            last_trk = (uint8_t)bi;
                            if (screen == SCR_FX) screen = SCR_EDIT;
                            if (kmode == KMODE_PLAY) {
                                ui_ev_push(UIEV_TRIG, (uint8_t)bi, (int8_t)pat.trk[bi].base_note, 117u);
                                if (live_rec && seq_running) {
                                    uint8_t s = trk_step[bi] > 0u ? (uint8_t)(trk_step[bi] - 1u) : 0u;
                                    step_put(&pat, (uint8_t)bi, s, 112, 0);
                                    dirty = 1u;
                                }
                            }
                        } else {
                            if (screen == SCR_FX && same_bus && bi == BUS_FX1 && pat.fx.fx1_algo == FXA_TAPE_DLY) {
                                fx1_page ^= 1u;
                            } else {
                                screen = SCR_FX;
                                fx1_page = 0u;
                            }
                        }
                        clamp_step_page();
                    }
                    continue;
                }
                int wi = find_white_idx(k);
                if (wi >= 0) {
                    int sidx = (int)step_page * 16 + wi;
                    if (sidx < (int)MAX_STEPS) {
                        held_step = (int8_t)sidx;
                        held_step_plocked = 0u;
                    }
                }
            }
            if (k_fall & (1u << k)) {
                int wi = find_white_idx(k);
                if (wi >= 0) {
                    int sidx = (int)step_page * 16 + wi;
                    if (held_step == sidx) {
                        if (!held_step_plocked) {
                            step_t *st = &pat.steps[sel_bus][sidx];
                            if (st->flags & SF_TRIG) {
                                st->flags = 0u;
                                plock_clear_step(&pat, sel_bus, (uint8_t)sidx);
                            } else {
                                st->flags = SF_TRIG;
                                if (st->vel == 0u) st->vel = 104u;
                            }
                            dirty = 1u;
                        }
                        held_step = -1;
                        held_step_plocked = 0u;
                    }
                }
            }
        }
    }

    handle_encoders();
    prev_keys = keys;
    prev_btns = btns;
}

static void update_leds(void)
{
    uint32_t b_led = 0u, k_led = 0u;
    int i;
    if (screen == SCR_HOME) b_led |= 1u << B_HOME;
    if (screen == SCR_EDIT) b_led |= 1u << B_EDIT;
    if (screen == SCR_ENV)  b_led |= 1u << B_ENV;
    if (screen == SCR_FLT)  b_led |= 1u << B_SEL;
    if (screen == SCR_TFX)  b_led |= 1u << B_FX;
    if (screen == SCR_LFO)  b_led |= 1u << B_LFO;
    if (screen == SCR_SEQ)  b_led |= 1u << B_SEQ;
    if (screen == SCR_GLO)  b_led |= 1u << B_GLO;
    if (screen == SCR_SAVE) b_led |= 1u << B_SAVE;
    if (chro_mode)          b_led |= 1u << B_ARP;
    if (seq_running)        b_led |= 1u << B_PLAY;
    if (live_rec)           b_led |= 1u << B_REC;
    if (kmode == KMODE_MUTE && ((plat_ms() >> 8) & 1u)) b_led |= 1u << B_HOME;

    if (!chro_mode) {
        for (i = 0; i < N_BUS; i++) {
            int on = 0;
            if (kmode == KMODE_MUTE) {
                if (i < N_TRACKS) on = !pat.trk[i].muted;
                else if (i == BUS_FX1) on = !pat.fx.fx1_muted;
                else if (i == BUS_FX2) on = !pat.fx.fx2_muted;
                else on = !pat.fx.mst_bypass;
            } else {
                on = (i == (int)sel_bus);
            }
            if (on) k_led |= 1u << BLACK_KEYS[i];
        }
        uint8_t cur_s = trk_step[sel_bus];
        uint8_t cur_prev = cur_s > 0u ? (uint8_t)(cur_s - 1u) : (uint8_t)(active_lane_len(sel_bus) - 1u);
        for (i = 0; i < 16; i++) {
            int sidx = (int)step_page * 16 + i;
            int on = (pat.steps[sel_bus][sidx].flags & SF_TRIG) != 0u;
            if (seq_running && sidx == (int)cur_prev) on = !on;
            if (on) k_led |= 1u << WHITE_KEYS[i];
        }
    } else {
        k_led = plat_keys();
    }
    plat_leds(b_led, k_led);
}

/* ---------------------------------------------------------- Minimal Digitakt/Rytm UI --- */
static void outline(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    cv_line(x, y, x + w - 1, y, c);
    cv_line(x, y + h - 1, x + w - 1, y + h - 1, c);
    cv_line(x, y, x, y + h - 1, c);
    cv_line(x + w - 1, y, x + w - 1, y + h - 1, c);
}

static void draw_header(const char *badge, const char *title, const char *right_txt, uint16_t right_col)
{
    int32_t bw = text_w(&FONT_B, badge) + 10;
    cv_rect(8, 7, bw, 18, FL_ORANGE);
    cv_text(13, 8, &FONT_B, badge, C_BLACK);
    cv_text(14 + bw, 8, &FONT_B, title, FL_ORANGE);
    if (right_txt && right_txt[0]) {
        int32_t rw = text_w(&FONT_XS, right_txt);
        cv_text(232 - rw, 10, &FONT_XS, right_txt, right_col);
    }
}

static void draw_dial(int32_t cx, int32_t cy, int32_t r, float v01, int bipolar,
                      const char *label, const char *valtxt, uint16_t arc_col)
{
    int32_t deg;
    if (v01 < 0.0f) v01 = 0.0f;
    if (v01 > 1.0f) v01 = 1.0f;
    /* Track arc 135..405 deg */
    for (deg = 135; deg <= 405; deg += 5) {
        float rad = (float)deg * (FM_PI / 180.0f);
        int32_t px = cx + (int32_t)(fm_cosf(rad) * (float)r);
        int32_t py = cy + (int32_t)(fm_sinf(rad) * (float)r);
        cv_rect(px, py, 2, 2, C_DIM);
    }
    int32_t end_d = 135 + (int32_t)(v01 * 270.0f);
    int32_t a0 = bipolar ? (end_d >= 270 ? 270 : end_d) : 135;
    int32_t a1 = bipolar ? (end_d >= 270 ? end_d : 270) : end_d;
    for (deg = a0; deg <= a1; deg += 3) {
        float rad = (float)deg * (FM_PI / 180.0f);
        int32_t px = cx + (int32_t)(fm_cosf(rad) * (float)r);
        int32_t py = cy + (int32_t)(fm_sinf(rad) * (float)r);
        cv_rect(px, py, 2, 2, arc_col);
    }
    {
        float rad = (float)end_d * (FM_PI / 180.0f);
        cv_line(cx, cy, cx + (int32_t)(fm_cosf(rad) * (float)(r - 2)),
                cy + (int32_t)(fm_sinf(rad) * (float)(r - 2)), FL_WHITE);
        cv_rect(cx - 1, cy - 1, 3, 3, FL_WHITE);
    }
    if (label) {
        int32_t lw = text_w(&FONT_T, label);
        cv_text(cx - lw / 2, cy + r + 4, &FONT_T, label, C_GRAY);
    }
    if (valtxt) {
        int32_t vw = text_w(&FONT_XS, valtxt);
        cv_text(cx - vw / 2, cy + r + 15, &FONT_XS, valtxt, FL_WHITE);
    }
}

static uint16_t knob_col_for(uint8_t lane, uint8_t pl_id)
{
    if (held_step >= 0 && pl_id != PL_NONE && plock_get(&pat, lane, (uint8_t)held_step, pl_id, 0))
        return FL_YELLOW;
    return FL_ORANGE;
}

static int32_t knob_val_u8(uint8_t lane, uint8_t pl_id, uint8_t base)
{
    int8_t v;
    if (held_step >= 0 && pl_id != PL_NONE && plock_get(&pat, lane, (uint8_t)held_step, pl_id, &v))
        return (int32_t)(uint8_t)v;
    return (int32_t)base;
}

static int32_t knob_val_s8(uint8_t lane, uint8_t pl_id, int8_t base)
{
    int8_t v;
    if (held_step >= 0 && pl_id != PL_NONE && plock_get(&pat, lane, (uint8_t)held_step, pl_id, &v))
        return (int32_t)v;
    return (int32_t)base;
}

/* ---------------- Verbatim Crescent AA primitives & visual headers (Flare palette) ---------------- */
#ifndef APP_MINSIZE
#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define APP_MINSIZE __attribute__((minsize))
#endif
#endif
#endif
#ifndef APP_MINSIZE
#define APP_MINSIZE
#endif

static APP_MINSIZE __attribute__((noinline)) void cv_blend_ex(int32_t x, int32_t y, uint16_t c, uint32_t a16,
                                                              int max_mode, int32_t cy0, int32_t cy1)
{
    cv_px_t *p;
    uint32_t sr, sg, sb, bg, br, bgg, bb, nr, ng, nb;
    if (!a16) return;
    y += cv_oy;
    if ((uint32_t)x >= cv_w || y < cy0 || y >= cy1) return;
    p = &cv_px[(uint32_t)y * cv_w + (uint32_t)x];
    if (a16 >= 16u && !max_mode) { *p = cv_pack(c); return; }
    if (a16 > 16u) a16 = 16u;
    sr = c >> 11; sg = (c >> 5) & 63u; sb = c & 31u;
    bg = cv_unpack(*p);
    br = bg >> 11; bgg = (bg >> 5) & 63u; bb = bg & 31u;
    if (max_mode) {
        nr = (sr * a16) >> 4; ng = (sg * a16) >> 4; nb = (sb * a16) >> 4;
        if (br > nr) nr = br;
        if (bgg > ng) ng = bgg;
        if (bb > nb) nb = bb;
    } else {
        uint32_t inv = 16u - a16;
        nr = (sr * a16 + br * inv) >> 4;
        ng = (sg * a16 + bgg * inv) >> 4;
        nb = (sb * a16 + bb * inv) >> 4;
    }
    *p = cv_pack((uint16_t)((nr << 11) | (ng << 5) | nb));
}

static inline int32_t aa_floor_i(float v) { int32_t i = (int32_t)v; return (v < (float)i) ? (i - 1) : i; }
static inline uint32_t aa_cov16(float f)
{
    if (f <= 0.0f) return 0u;
    if (f >= 1.0f) return 16u;
    return (uint32_t)(f * 16.0f + 0.5f);
}

static APP_MINSIZE __attribute__((noinline)) void cv_dot_aa_clip(float cx, float cy, float r, uint16_t c,
                                                                 int32_t cy0, int32_t cy1)
{
    int32_t icx = aa_floor_i(cx + 0.5f), icy = aa_floor_i(cy + 0.5f);
    int32_t pad = (int32_t)(r + 1.5f), dx, dy;
    float lim = r + 0.6f, lim2 = lim * lim;
    for (dy = -pad; dy <= pad; dy++) {
        float fy = (float)(icy + dy) - cy;
        for (dx = -pad; dx <= pad; dx++) {
            float fx = (float)(icx + dx) - cx;
            float d2 = fx * fx + fy * fy;
            if (d2 < lim2) {
                uint32_t a = aa_cov16(r + 0.5f - fm_sqrtf(d2));
                if (a) cv_blend_ex(icx + dx, icy + dy, c, a, 0, cy0, cy1);
            }
        }
    }
}

static APP_MINSIZE __attribute__((noinline)) void cv_aa_pair(int32_t a, int32_t b, int steep, uint16_t c,
                                                             float w0, float w1, int max_mode, int32_t cy0, int32_t cy1)
{
    int32_t x0 = steep ? b : a, y0 = steep ? a : b;
    cv_blend_ex(x0, y0, c, aa_cov16(w0), max_mode, cy0, cy1);
    cv_blend_ex(x0 + (steep ? 1 : 0), y0 + (steep ? 0 : 1), c, aa_cov16(w1), max_mode, cy0, cy1);
}

static APP_MINSIZE __attribute__((noinline)) void cv_line_aa_clip(float x0, float y0, float x1, float y1,
                                                                  uint16_t c, int max_mode, int32_t cy0, int32_t cy1)
{
    float dx = x1 - x0, dy = y1 - y0, grad, xend, yend, xgap, intery, fp;
    int steep = fm_fabsf(dy) > fm_fabsf(dx);
    int32_t xpxl1, ypxl1, xpxl2, ypxl2, x, iy;
    if (steep) { float t = x0; x0 = y0; y0 = t; t = x1; x1 = y1; y1 = t; }
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    dx = x1 - x0; dy = y1 - y0;
    grad = (dx < 1e-4f) ? 1.0f : (dy / dx);

    xend = (float)aa_floor_i(x0 + 0.5f);
    yend = y0 + grad * (xend - x0);
    xgap = 1.0f - (x0 + 0.5f - xend);
    xpxl1 = (int32_t)xend; ypxl1 = aa_floor_i(yend);
    fp = yend - (float)ypxl1;
    cv_aa_pair(xpxl1, ypxl1, steep, c, (1.0f - fp) * xgap, fp * xgap, max_mode, cy0, cy1);
    intery = yend + grad;

    xend = (float)aa_floor_i(x1 + 0.5f);
    yend = y1 + grad * (xend - x1);
    xgap = (x1 + 0.5f) - xend;
    xpxl2 = (int32_t)xend; ypxl2 = aa_floor_i(yend);
    fp = yend - (float)ypxl2;
    cv_aa_pair(xpxl2, ypxl2, steep, c, (1.0f - fp) * xgap, fp * xgap, max_mode, cy0, cy1);
    if (xpxl2 - xpxl1 > 340) xpxl2 = xpxl1 + 340;
    for (x = xpxl1 + 1; x < xpxl2; x++) {
        iy = aa_floor_i(intery);
        fp = intery - (float)iy;
        cv_aa_pair(x, iy, steep, c, 1.0f - fp, fp, max_mode, cy0, cy1);
        intery += grad;
    }
}

static void fl_sel_osc_k_now(float k[4])
{
    const track_cfg_t *c = &pat.trk[last_trk];
    int i;
    for (i = 0; i < 4; i++)
        k[i] = (float)knob_val_u8(last_trk, (uint8_t)(PL_K1 + i), c->k[i]) * 0.01f;
}

static inline void voice_riftia_spectrum(float k0, float k1, float k2, float k3, float bumps,
                                         float ratios[16], float amps[16])
{
    riftia_eval_spectrum(k0, k1, k2, k3, bumps, ratios, amps);
}

static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float plaits_wavshp_sample(float ph, float k1, float k2, float k3, float k4, float note)
{
    (void)ph; (void)k1; (void)k2; (void)k3; (void)k4; (void)note; return 0.0f;
}
static inline float plaits_wavtbl_sample(float u, float k3, float r, float k2)
{
    (void)u; (void)k3; (void)r; (void)k2; return 0.0f;
}

#define CRESCENT_LOGO_W FLARE_LOGO_W
#define CRESCENT_LOGO_H FLARE_LOGO_H
static const uint8_t *crescent_logo_unpack(void)
{
    static uint8_t bits[(FLARE_LOGO_W * FLARE_LOGO_H + 7) / 8];
    static uint8_t ready = 0u;
    if (!ready) {
        uint32_t i, idx = 0u;
        int bit = 0;
        memset(bits, 0, sizeof(bits));
        for (i = 0; i < (uint32_t)sizeof(flare_logo_rle); i++) {
            uint8_t cnt = flare_logo_rle[i];
            while (cnt-- && idx < (uint32_t)(FLARE_LOGO_W * FLARE_LOGO_H)) {
                if (bit) bits[idx >> 3] |= (uint8_t)(0x80u >> (idx & 7u));
                idx++;
            }
            bit ^= 1;
        }
        ready = 1u;
    }
    return bits;
}

enum { SAP_LATEX = 0, SAP_WOUND = 1, SAP_CONE = 2, SAP_SLICE = 3, SAP_BURL = 4 };

#define FLARE_BUILD    1
#define CR_YELLOW      FL_ORANGE
#define CR_YELLOW_DIM  FL_ORANGE_DIM
#define CR_GREEN       FL_YELLOW
#define CR_GREEN_DIM   FL_YELLOW_DIM
#define CR_WHITE       FL_WHITE
#define CR_RED         FL_RED

#include "plaity_viz.h"
#include "sap_viz.h"
#include "crescent_fx_viz.h"

static void draw_screen_home(void)
{
    char badge[8], v0[10], v1[10], v2[10], v3[10];
    int i;
    badge[0] = 'P'; badge[1] = '0'; badge[2] = (char)('1' + cur_pat_idx); badge[3] = 0;
    uint16_t mc = (kmode == KMODE_MUTE) ? FL_YELLOW : C_GRAY;
    draw_header(badge, pat.name, KMODE_NAMES[kmode], mc);

    /* 8 minimal vertical level & peak bars */
    for (i = 0; i < N_TRACKS; i++) {
        int32_t x = 12 + i * 28;
        int is_sel = (i == (int)last_trk);
        int is_m = pat.trk[i].muted != 0u;
        cv_rect(x + 10, 44, 2, 86, C_LINE);
        if (!is_m) {
            int32_t bh = (int32_t)pat.trk[i].level * 86 / 100;
            int32_t ph = (int32_t)(g_vviz.peak[i] * 86.0f);
            if (ph > 86) ph = 86;
            if (bh > 0) cv_rect(x + 3, 130 - bh, 15, bh, FL_ORANGE_DIM);
            if (ph > 0) cv_rect(x + 5, 130 - ph, 11, ph, is_sel ? FL_YELLOW : FL_WHITE);
        } else {
            cv_line(x + 4, 87, x + 16, 87, C_DIM);
        }
        const char *sn = MCH_SHORT[pat.trk[i].machine];
        int32_t sw = text_w(&FONT_T, sn);
        if (is_sel) {
            cv_rect(x + 1, 138, 19, 14, FL_ORANGE);
            cv_text(x + (21 - sw) / 2, 139, &FONT_T, sn, C_BLACK);
        } else {
            cv_text(x + (21 - sw) / 2, 139, &FONT_T, sn, is_m ? C_DIM : C_GRAY);
        }
    }

    {
        const track_cfg_t *c = &pat.trk[last_trk];
        int32_t lv = knob_val_u8(last_trk, PL_LEVEL,  c->level);
        int32_t pn = knob_val_s8(last_trk, PL_PAN,    c->pan);
        int32_t sa = knob_val_u8(last_trk, PL_SEND_A, c->send_a);
        int32_t sb = knob_val_u8(last_trk, PL_SEND_B, c->send_b);
        fmt_u_suf(lv, "%", v0);
        if (pn == 0) str_set(v1, "C"); else fmt_signed(pn, "", v1);
        fmt_u_suf(sa, "%", v2);
        fmt_u_suf(sb, "%", v3);
        draw_dial(34,  184, 17, (float)lv * 0.01f, 0, "LEVEL",  v0, knob_col_for(last_trk, PL_LEVEL));
        draw_dial(91,  184, 17, (float)(pn + 50) * 0.01f, 1, "PAN", v1, knob_col_for(last_trk, PL_PAN));
        draw_dial(148, 184, 17, (float)sa * 0.01f, 0, "SEND A", v2, knob_col_for(last_trk, PL_SEND_A));
        draw_dial(205, 184, 17, (float)sb * 0.01f, 0, "SEND B", v3, knob_col_for(last_trk, PL_SEND_B));
    }
}

static uint8_t  smpl_viz_slot = 255u;
static uint8_t  smpl_viz_env[64];

static void refresh_sample_viz(uint8_t slot)
{
    if (smpl_viz_slot == slot) return;
    smpl_viz_slot = slot;
    memset(smpl_viz_env, 0, sizeof(smpl_viz_env));
    if (!g_sbank.count) return;
    sample_voice_t sv;
    memset(&sv, 0, sizeof(sv));
    sample_voice_trigger(&sv, &g_sbank, slot, 60.0f, 0.0f, 1.0f, 0.5f, 1.0f);
    if (!sv.active) return;
    uint32_t total = sv.nframes;
    if (total < 64u) return;
    uint32_t step = total / 64u;
    float raw[64];
    float max_pk = 1e-4f;
    uint32_t b, j;
    for (b = 0; b < 64u; b++) {
        float pk = 0.0f;
        for (j = 0; j < step; j++) {
            float y = fm_fabsf(ima_step_one(&sv));
            if (y > pk) pk = y;
        }
        raw[b] = pk;
        if (pk > max_pk) max_pk = pk;
    }
    float inv = 1.0f / max_pk;
    for (b = 0; b < 64u; b++) {
        float n = fm_sqrtf(raw[b] * inv);
        int32_t q = (int32_t)(n * 255.0f);
        smpl_viz_env[b] = (uint8_t)(q > 255 ? 255 : q);
    }
}

static void draw_screen_edit(void)
{
    static const char *const RINGY_SHORT[4] = { "MODAL", "SYMPATH", "STRING", "FM" };
    static const char *const BODY_SHORT[5]  = { "ICE", "METAL", "CRYSTAL", "GLASS", "WOOD" };
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], rtxt[16], vt[4][10];
    int i;
    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    if (c->machine == MCH_SAMPLE) {
        str_set(title, sample_bank_name(&g_sbank, c->sub));
        refresh_sample_viz(c->sub);
    } else {
        str_set(title, MCH_NAMES[c->machine]);
    }
    /* Show ALGO's active parameter cleanly in top-right so nothing is hidden off-screen */
    rtxt[0] = 0;
    if (c->machine == MCH_SAMPLE) {
        str_set(rtxt, "S");
        itoa_dec((int32_t)(c->sub + 1u), rtxt + 1);
    } else if (c->machine == MCH_RINGY) {
        str_set(rtxt, RINGY_SHORT[c->sub & 3u]);
    } else if (c->machine == MCH_RAINS || c->machine == MCH_DRYAD || c->machine == MCH_TRYAD) {
        str_set(rtxt, BODY_SHORT[c->sub % 5u]);
    } else {
        int32_t dec = knob_val_u8(last_trk, PL_DECAY, c->decay);
        str_set(rtxt, "DEC ");
        fmt_u_suf(dec, "%", rtxt + 4);
    }
    draw_header(badge, title, rtxt, FL_WHITE);

    float k0 = (float)knob_val_u8(last_trk, PL_K1, c->k[0]) * 0.01f;
    float k1 = (float)knob_val_u8(last_trk, PL_K2, c->k[1]) * 0.01f;
    float k2 = (float)knob_val_u8(last_trk, PL_K3, c->k[2]) * 0.01f;
    float k3 = (float)knob_val_u8(last_trk, PL_K4, c->k[3]) * 0.01f;
    float pk = g_vviz.peak[last_trk];

    /* Exact Crescent visualizers reused verbatim in Flare palette */
    if (c->machine == MCH_SAMPLE) {
        cv_line(14, 100, 226, 100, C_LINE);
        int32_t st_x = 14 + ((int32_t)c->k[1] * 106) / 100;
        int32_t dec_bin = 8 + ((int32_t)c->k[2] * 56) / 100;
        for (i = 0; i < 64; i++) {
            int32_t sx = 14 + (i * 212) / 63;
            int32_t h = ((int32_t)smpl_viz_env[i] * 52) / 255;
            if (h < 1) h = 1;
            uint16_t col = (i <= dec_bin) ? FL_ORANGE : FL_ORANGE_DIM;
            cv_line(sx, 100 - h, sx, 100 + h, col);
        }
        cv_line(st_x, 44, st_x, 156, pk > 0.04f ? FL_YELLOW : FL_WHITE);
    } else if (c->machine >= MCH_PL_BD && c->machine <= MCH_PL_VA) {
        draw_plaity_viz(c->machine);
    } else if (c->machine == MCH_RAINS) {
        draw_rains_viz(1.0f - (float)c->atk * 0.01f, (float)(c->sub % 5u) * 0.25f);
    } else if (c->machine == MCH_SWARMZ) {
        draw_swarmz_viz(0.5f, (float)(c->sub % 4u) * 0.33f);
    } else if (c->machine == MCH_RIFTIA) {
        draw_riftia_viz(0.5f, 0.25f);
    } else if (c->machine == MCH_DRYAD) {
        (void)pv_begin_frame(0, 0, 0);
        draw_dryad_viz(k0, k1, k2, k3, 0.35f, (float)(c->sub % 5u) * 0.25f, pv_hit_env, 0);
    } else if (c->machine == MCH_TRYAD) {
        (void)pv_begin_frame(0, 0, 0);
        draw_tryad_viz(k0, k1, k2, k3, 0.35f, (float)(c->sub % 5u) * 0.25f, pv_hit_env, 0);
    } else if (c->machine == MCH_RINGY) {
        (void)pv_begin_frame(0, 0, 0);
        draw_rings_viz((uint8_t)(c->sub % N_RINGS_MODEL), k0, k1, k2, k3,
                       pv_hit_env, pk > 0.015f, pv_anim_t, 2);
    } else {
        /* LXR-02 drum machines: live oscilloscope */
        cv_line(14, 100, 226, 100, C_LINE);
        int32_t px = 14, py = 100;
        for (i = 0; i < 64; i++) {
            int32_t sx = 14 + (i * 212) / 63;
            int32_t sy = 100 - (int32_t)(g_vviz.wave[i] * 52.0f);
            if (sy < 40) sy = 40;
            if (sy > 160) sy = 160;
            if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
            px = sx; py = sy;
        }
        if (pk > 0.05f) {
            cv_line(14, 48, 14, 152, FL_YELLOW);
        }
    }

    for (i = 0; i < 4; i++) {
        int32_t kv = knob_val_u8(last_trk, (uint8_t)(PL_K1 + i), c->k[i]);
        if (c->machine == MCH_SAMPLE && i == 0) {
            fmt_signed((kv - 50) * 12 / 50, "st", vt[i]);
            draw_dial(34 + i * 57, 193, 15, (float)kv * 0.01f, 1, MCH_K_LABELS[c->machine][i], vt[i],
                      knob_col_for(last_trk, (uint8_t)(PL_K1 + i)));
        } else {
            fmt_u_suf(kv, "%", vt[i]);
            draw_dial(34 + i * 57, 193, 15, (float)kv * 0.01f, 0, MCH_K_LABELS[c->machine][i], vt[i],
                      knob_col_for(last_trk, (uint8_t)(PL_K1 + i)));
        }
    }
}

/* ENV button: Dedicated Track AMP Envelope (Attack / Hold / Decay / Choke + ALGO Curve) */
static void draw_screen_env(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], rtxt[14], v0[10], v1[10], v2[10], v3[10];
    int32_t atk = knob_val_u8(last_trk, PL_ATK,   c->atk);
    int32_t hld = knob_val_u8(last_trk, PL_HOLD,  c->hold);
    int32_t dec = knob_val_u8(last_trk, PL_DECAY, c->decay);
    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, "AMP ");
    str_append(title, EMODE_NAMES[c->env_mode < N_EMODE ? c->env_mode : 0]);
    if (c->env_curve < 14u) str_set(rtxt, "EXP");
    else if (c->env_curve > 86u) str_set(rtxt, "LOG");
    else if (c->env_curve >= 46u && c->env_curve <= 54u) str_set(rtxt, "LIN");
    else { str_set(rtxt, "CRV "); fmt_u_suf(c->env_curve, "%", rtxt + 4); }
    draw_header(badge, title, rtxt, FL_WHITE);

    draw_env_ahd_fl(c->env_mode, (float)atk * 0.01f, (float)hld * 0.01f, (float)dec * 0.01f,
                    (float)c->env_curve * 0.01f, g_vviz.env_amp[last_trk]);

    fmt_u_suf(atk, "%", v0);
    fmt_u_suf(hld, "%", v1);
    fmt_u_suf(dec, "%", v2);
    if (c->choke == 0u) str_set(v3, "OFF");
    else { v3[0] = 'G'; v3[1] = (char)('0' + c->choke); v3[2] = 0; }
    draw_dial(34,  193, 15, (float)atk * 0.01f, 0, "ATTACK", v0, knob_col_for(last_trk, PL_ATK));
    draw_dial(91,  193, 15, (float)hld * 0.01f, 0, "HOLD",   v1, knob_col_for(last_trk, PL_HOLD));
    draw_dial(148, 193, 15, (float)dec * 0.01f, 0, "DECAY",  v2, knob_col_for(last_trk, PL_DECAY));
    draw_dial(205, 193, 15, (float)c->choke * 0.5f, 0, "CHOKE", v3, FL_ORANGE);
}

/* SEL button: Dedicated Track FILTER (Cutoff / Reso / Flt Env / Flt Dec + ALGO Keytrack) */
static void draw_screen_flt(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], rtxt[14], v0[10], v1[10], v2[10], v3[10];
    int i;
    int32_t cut  = knob_val_u8(last_trk, PL_CUTOFF,  c->cutoff);
    int32_t res  = knob_val_u8(last_trk, PL_RESO,    c->reso);
    int32_t fenv = knob_val_u8(last_trk, PL_FLT_ENV, c->flt_env);
    int32_t fdec = knob_val_u8(last_trk, PL_FLT_DEC, c->flt_dec);
    float cut01 = 0.08f + (float)cut * 0.0086f;
    float res01 = (float)res * 0.01f;
    float env_off = ((float)fenv - 50.0f) * 0.014f * g_vviz.env_flt[last_trk];
    float cut_live = fm_clampf(cut01 + env_off, 0.05f, 0.96f);

    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, "FLT ");
    str_append(title, FLT_NAMES[c->flt_type < N_FLT ? c->flt_type : 0]);
    str_set(rtxt, "KEY ");
    fmt_u_suf(c->flt_keytrk, "%", rtxt + 4);
    draw_header(badge, title, rtxt, FL_WHITE);

    cv_line(14, 152, 226, 152, C_LINE);
    {
        int32_t px = 14, py = 110;
        for (i = 0; i <= 52; i++) {
            float u = (float)i / 52.0f;
            int32_t sx = 14 + i * 4;
            float d = (u - cut_live) * 4.5f;
            float resp;
            if (c->flt_type == FLT_HP || (c->flt_type == FLT_DJ && cut_live >= 0.5f))
                resp = u < cut_live ? 1.0f / (1.0f + d * d * 4.0f) : 1.0f;
            else if (c->flt_type == FLT_BP)
                resp = 1.0f / (1.0f + d * d * 5.0f);
            else
                resp = u > cut_live ? 1.0f / (1.0f + d * d * (c->flt_type == FLT_LP24 ? 6.0f : 3.0f)) : 1.0f;
            float peak = res01 * 1.15f / (1.0f + d * d * 18.0f);
            float mag = resp + peak;
            if (mag > 2.1f) mag = 2.1f;
            int32_t sy = 150 - (int32_t)(mag * 48.0f);
            if (sy < 42) sy = 42;
            if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
            px = sx; py = sy;
        }
        int32_t cx_dot = 14 + (int32_t)(cut_live * 208.0f);
        int32_t cy_dot = 150 - (int32_t)((1.0f + res01) * 48.0f);
        if (cy_dot < 44) cy_dot = 44;
        cv_rect(cx_dot - 2, cy_dot - 2, 5, 5, FL_YELLOW);
    }

    fmt_u_suf(cut, "%", v0);
    fmt_u_suf(res, "%", v1);
    fmt_signed(fenv - 50, "", v2);
    fmt_u_suf(fdec, "%", v3);
    draw_dial(34,  193, 15, (float)cut  * 0.01f, 0, "CUTOFF",  v0, knob_col_for(last_trk, PL_CUTOFF));
    draw_dial(91,  193, 15, (float)res  * 0.01f, 0, "RESO",    v1, knob_col_for(last_trk, PL_RESO));
    draw_dial(148, 193, 15, (float)fenv * 0.01f, 1, "FLT ENV", v2, knob_col_for(last_trk, PL_FLT_ENV));
    draw_dial(205, 193, 15, (float)fdec * 0.01f, 0, "FLT DEC", v3, knob_col_for(last_trk, PL_FLT_DEC));
}

/* FX button: Dedicated Per-Track Insert FX — Crescent BARK (7 modes + Ring Mod, verbatim Crescent visual!) */
static void draw_screen_tfx(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], rtxt[14], v0[10], v1[10], v2[10], v3[10];
    int32_t drv  = knob_val_u8(last_trk, PL_DRIVE,     c->drive);
    int32_t lvl  = knob_val_u8(last_trk, PL_BARK_LVL,  c->bark_level);
    int32_t bias = knob_val_u8(last_trk, PL_BARK_BIAS, c->bark_bias);
    int32_t tone = knob_val_u8(last_trk, PL_BARK_TONE, c->bark_tone);
    int32_t rm   = knob_val_u8(last_trk, PL_BARK_RM,   c->bark_rm_mix);
    uint8_t bm   = c->bark_mode < N_BARK ? c->bark_mode : BARK_BYPASS;

    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, "BARK ");
    str_append(title, BARK_NAMES[bm]);
    if (tfx_page) {
        str_set(rtxt, "2/2 RM");
    } else {
        str_set(rtxt, "RM ");
        fmt_u_suf(rm, "%", rtxt + 3);
    }
    draw_header(badge, title, rtxt, rm > 0 ? FL_YELLOW : FL_WHITE);

    draw_fx_bark_fl(bm, (float)drv * 0.01f, (float)lvl * 0.01f, (float)bias * 0.01f, g_vviz.peak[last_trk]);

    if (!tfx_page) {
        const char *l0 = (bm == BARK_CRUSH) ? "RATE" : "DRIVE";
        const char *l2 = (bm == BARK_CRUSH) ? "BITS" : ((bm == BARK_DRYAD) ? "FOLD" : "BIAS");
        fmt_u_suf(drv, "%", v0);
        fmt_u_suf(lvl, "%", v1);
        fmt_u_suf(bias, "%", v2);
        if (tone < 45) { str_set(v3, "LP "); fmt_u_suf(tone, "", v3 + 3); }
        else if (tone > 55) { str_set(v3, "HP "); fmt_u_suf(tone, "", v3 + 3); }
        else str_set(v3, "FLAT");
        draw_dial(34,  193, 15, (float)drv  * 0.01f, 0, l0,      v0, knob_col_for(last_trk, PL_DRIVE));
        draw_dial(91,  193, 15, (float)lvl  * 0.01f, 0, "LEVEL", v1, knob_col_for(last_trk, PL_BARK_LVL));
        draw_dial(148, 193, 15, (float)bias * 0.01f, 0, l2,      v2, knob_col_for(last_trk, PL_BARK_BIAS));
        draw_dial(205, 193, 15, (float)tone * 0.01f, 1, "TONE",  v3, knob_col_for(last_trk, PL_BARK_TONE));
    } else {
        float r_hz = 20.0f * fm_exp2f(((float)c->bark_rm_freq * 0.01f) * 7.6438f);
        fmt_u_suf((int32_t)(r_hz + 0.5f), "Hz", v0);
        if (c->bark_rm_wave < 25u) str_set(v1, "SIN");
        else if (c->bark_rm_wave < 75u) str_set(v1, "TRI");
        else str_set(v1, "SQR");
        str_set(v2, (c->bark_flags & 1u) ? "PRE FLT" : "PST FLT");
        fmt_u_suf(rm, "%", v3);
        draw_dial(34,  193, 15, (float)c->bark_rm_freq * 0.01f, 0, "RM FRQ", v0, FL_ORANGE);
        draw_dial(91,  193, 15, (float)c->bark_rm_wave * 0.01f, 0, "RM WAV", v1, FL_ORANGE);
        draw_dial(148, 193, 15, (c->bark_flags & 1u) ? 1.0f : 0.0f, 0, "ROUTE", v2, FL_ORANGE);
        draw_dial(205, 193, 15, (float)rm * 0.01f, 0, "RM MIX", v3, knob_col_for(last_trk, PL_BARK_RM));
    }
}

static void draw_screen_lfo(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[24], v0[10], v1[10];
    int i;
    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, LW_NAMES[c->lfo_wave]);
    str_append(title, " ");
    str_append(title, LDEST_NAMES[c->lfo_dest]);
    draw_header(badge, title, LMODE_NAMES[c->lfo_mode], C_GRAY);

    cv_line(16, 100, 224, 100, C_LINE);
    {
        int32_t px = 16, py = 100;
        for (i = 0; i <= 52; i++) {
            float p = (float)i / 52.0f;
            float w = 0.0f;
            switch (c->lfo_wave) {
            case LW_SIN:  w = fm_sinf(p * FM_TWO_PI); break;
            case LW_TRI:  w = 1.0f - 4.0f * fm_fabsf(p - 0.5f); break;
            case LW_SAW:  w = 1.0f - 2.0f * p; break;
            case LW_RAMP: w = 2.0f * p - 1.0f; break;
            case LW_SQR:  w = p < 0.5f ? 1.0f : -1.0f; break;
            case LW_EXP:  w = (1.0f - p) * (1.0f - p) * 2.0f - 1.0f; break;
            default:      w = ((i / 6) & 1) ? 0.6f : -0.7f; break;
            }
            int32_t sx = 16 + i * 4;
            int32_t sy = 100 - (int32_t)(w * 42.0f);
            if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
            px = sx; py = sy;
        }
    }
    int32_t rt = knob_val_u8(last_trk, PL_LFO_RATE,  c->lfo_rate);
    int32_t dp = knob_val_s8(last_trk, PL_LFO_DEPTH, c->lfo_depth);
    fmt_u_suf(rt, "%", v0);
    fmt_signed(dp, "%", v1);
    draw_dial(34,  193, 15, (float)rt * 0.01f, 0, "RATE",  v0, knob_col_for(last_trk, PL_LFO_RATE));
    draw_dial(91,  193, 15, (float)(dp + 100) * 0.005f, 1, "DEPTH", v1, knob_col_for(last_trk, PL_LFO_DEPTH));
    draw_dial(148, 193, 15, (float)c->lfo_dest / (float)(N_LDEST - 1), 0, "DEST", LDEST_NAMES[c->lfo_dest], FL_ORANGE);
    draw_dial(205, 193, 15, (float)c->lfo_mode / (float)(N_LMODE - 1), 0, "MODE", LMODE_NAMES[c->lfo_mode], FL_ORANGE);
}

static void draw_screen_seq(void)
{
    char badge[6], pg[16], v1[8], v2[8], v3[8];
    int s;
    if (sel_bus < N_TRACKS) { badge[0] = 'T'; badge[1] = (char)('1' + sel_bus); badge[2] = 0; }
    else if (sel_bus == BUS_FX1) str_set(badge, "FX1");
    else if (sel_bus == BUS_FX2) str_set(badge, "FX2");
    else str_set(badge, "MST");

    uint8_t len = active_lane_len(sel_bus);
    uint8_t npages = (uint8_t)(((len > 0u ? len : 1u) + 15u) >> 4);
    pg[0] = (char)('1' + step_page); pg[1] = '/'; pg[2] = (char)('0' + npages); pg[3] = ' '; pg[4] = 0;
    { char bpm_t[10]; fmt_u_suf(glo.tempo_bpm, "B", bpm_t); str_append(pg, bpm_t); }
    draw_header(badge, "SEQ", pg, FL_WHITE);

    /* Minimal page dots */
    {
        int32_t total_w = (int32_t)npages * 14 - 6;
        int32_t x0 = (240 - total_w) / 2;
        int p;
        for (p = 0; p < (int)npages; p++)
            cv_rect(x0 + p * 14, 38, 8, 3, p == (int)step_page ? FL_ORANGE : C_DIM);
    }

    /* Clean Digitakt 4x4 geometric step squares (NO text inside cells!) */
    uint8_t cur_s = trk_step[sel_bus];
    uint8_t cur_prev = cur_s > 0u ? (uint8_t)(cur_s - 1u) : (uint8_t)(len - 1u);
    for (s = 0; s < 16; s++) {
        int sidx = (int)step_page * 16 + s;
        int32_t x = 34 + (s & 3) * 46;
        int32_t y = 52 + (s >> 2) * 24;
        int on = (sidx < (int)len) && ((pat.steps[sel_bus][sidx].flags & SF_TRIG) != 0u);
        int pl = on && plock_step_has(&pat, sel_bus, (uint8_t)sidx);
        int is_cur = seq_running && (sidx == (int)cur_prev);
        int is_held = (sidx == (int)held_step);
        if (is_cur) {
            cv_rect(x, y, 34, 16, FL_YELLOW);
        } else if (on) {
            cv_rect(x, y, 34, 16, FL_ORANGE);
            if (pl) cv_rect(x + 14, y + 5, 6, 6, C_BLACK);
        } else {
            outline(x, y, 34, 16, sidx < (int)len ? C_DIM : C_LINE);
        }
        if (is_held) {
            outline(x - 1, y - 1, 36, 18, FL_WHITE);
            outline(x, y, 34, 16, FL_WHITE);
        }
    }

    /* Knobs reflect held step (or active step defaults) */
    int ref_s = held_step >= 0 ? (int)held_step : (int)step_page * 16;
    const step_t *st = &pat.steps[sel_bus][ref_s];
    uint8_t cond = st->cond_micro & 0x0Fu;
    int32_t mic  = (int32_t)(st->cond_micro >> 4) - 7;
    uint8_t rtrg = (st->flags & SF_RETRIG_MASK) >> SF_RETRIG_SHIFT;
    fmt_signed(mic, "", v1);
    v2[0] = (char)('1' + rtrg); v2[1] = 'x'; v2[2] = 0;
    itoa_dec(st->vel, v3);
    uint16_t hc = held_step >= 0 ? FL_YELLOW : FL_ORANGE;
    draw_dial(34,  193, 15, (float)cond / (float)(N_COND - 1), 0, "PROB",   COND_NAMES[cond], hc);
    draw_dial(91,  193, 15, (float)(mic + 7) / 14.0f,          1, "MICRO",  v1,               hc);
    draw_dial(148, 193, 15, (float)rtrg / 3.0f,                0, "RETRIG", v2,               hc);
    draw_dial(205, 193, 15, (float)st->vel / 127.0f,           0, "VEL",    v3,               hc);
}

static void draw_screen_fx(void)
{
    static const char *const SAP_S[5]  = { "LATEX", "WOUND", "CONE", "SLICE", "BURL" };
    static const char *const CLD_S[2]  = { "STRCH", "LOOP" };
    static const char *const BDY_S[3]  = { "1X", "+12", "-12" };
    char v[4][10];
    int i;
    if (sel_bus == BUS_MASTER) {
        char sc_lbl[10];
        str_set(sc_lbl, "SC:");
        str_append(sc_lbl, SC_NAMES[pat.fx.mst_sc_src]);
        draw_header("MST", MDRV_NAMES[pat.fx.mst_drv_type], sc_lbl,
                    pat.fx.mst_sc_src != SC_OFF ? FL_YELLOW : C_GRAY);

        /* Left: 2x Tube/Tape Drive transfer curve */
        int32_t bcx = 62, bcy = 100;
        cv_line(16, bcy, 108, bcy, C_LINE);
        cv_line(bcx, 54, bcx, 146, C_LINE);
        float drv01 = (float)knob_val_u8(BUS_MASTER, PL_MST_DRIVE, pat.fx.mst_drive) * 0.01f;
        float gain = 1.0f + drv01 * drv01 * 4.5f;
        {
            int32_t px = 16, py = 142;
            for (i = 0; i <= 32; i++) {
                float x = -1.0f + 2.0f * (float)i / 32.0f;
                float s = x * gain;
                float y = (s > 3.0f ? 1.0f : (s < -3.0f ? -1.0f : s * (27.0f + s * s) / (27.0f + 9.0f * s * s)));
                int32_t sx = bcx + (int32_t)(x * 42.0f);
                int32_t sy = bcy - (int32_t)(y * 42.0f);
                if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
                px = sx; py = sy;
            }
            float op = g_fviz.mst_in_peak > 0.05f ? g_fviz.mst_in_peak : 0.45f;
            if (op > 1.0f) op = 1.0f;
            float s = op * gain;
            float oy = s * (27.0f + s * s) / (27.0f + 9.0f * s * s);
            cv_rect(bcx + (int32_t)(op * 42.0f) - 2, bcy - (int32_t)(oy * 42.0f) - 2, 5, 5, FL_YELLOW);
        }

        /* Right: Sidechain Comp knee + slim Solar Yellow vertical GR bar */
        int32_t rx0 = 124, ry0 = 54, rs = 86;
        cv_line(rx0, ry0 + rs, rx0 + rs, ry0, C_DIM);
        int32_t thr = knob_val_u8(BUS_MASTER, PL_MST_THRESH, pat.fx.mst_thresh);
        float kpos = 1.0f - (float)thr * 0.0085f;
        int32_t kx = rx0 + (int32_t)(kpos * (float)rs);
        int32_t ky = ry0 + rs - (int32_t)(kpos * (float)rs);
        int32_t ey = ky - (int32_t)((1.0f - kpos) * (float)rs * 0.22f);
        cv_line(rx0, ry0 + rs, kx, ky, FL_ORANGE);
        cv_line(kx, ky, rx0 + rs, ey, FL_YELLOW);
        cv_rect(kx - 2, ky - 2, 5, 5, FL_WHITE);
        /* Vertical GR bar */
        outline(218, 54, 8, 86, C_DIM);
        {
            int32_t grh = (int32_t)(g_fviz.gr_norm * 82.0f);
            if (grh > 82) grh = 82;
            if (grh > 0) cv_rect(220, 56, 4, grh, FL_YELLOW);
        }

        int32_t dv = knob_val_u8(BUS_MASTER, PL_MST_DRIVE,  pat.fx.mst_drive);
        int32_t rl = knob_val_u8(BUS_MASTER, PL_MST_REL,    pat.fx.mst_rel);
        int32_t mx = knob_val_u8(BUS_MASTER, PL_MST_MIX,    pat.fx.mst_mix);
        fmt_u_suf(dv, "%", v[0]);
        fmt_signed(-(thr * 36 / 100), "dB", v[1]);
        fmt_u_suf(25 + rl * 4, "ms", v[2]);
        fmt_u_suf(mx, "%", v[3]);
        draw_dial(34,  193, 15, (float)dv  * 0.01f, 0, "DRIVE",  v[0], knob_col_for(BUS_MASTER, PL_MST_DRIVE));
        draw_dial(91,  193, 15, (float)thr * 0.01f, 0, "THRESH", v[1], knob_col_for(BUS_MASTER, PL_MST_THRESH));
        draw_dial(148, 193, 15, (float)rl  * 0.01f, 0, "REL",    v[2], knob_col_for(BUS_MASTER, PL_MST_REL));
        draw_dial(205, 193, 15, (float)mx  * 0.01f, 0, "MIX",    v[3], knob_col_for(BUS_MASTER, PL_MST_MIX));
        return;
    }

    if (sel_bus == BUS_FX2) {
        char rtxt[12];
        if (pat.fx.fx2_muted) str_set(rtxt, "MUTED");
        else { str_set(rtxt, "RET "); fmt_u_suf(pat.fx.fx2_ret, "%", rtxt + 4); }
        draw_header("FX2", FXB_NAMES[pat.fx.fx2_algo], rtxt, pat.fx.fx2_muted ? FL_YELLOW : FL_WHITE);
        fx_viz_tick_phases();
        {
            float dec  = (float)knob_val_u8(BUS_FX2, PL_FX2_K1, pat.fx.fx2_k[0]) * 0.01f;
            float damp = (float)knob_val_u8(BUS_FX2, PL_FX2_K2, pat.fx.fx2_k[1]) * 0.01f;
            float diff = (float)knob_val_u8(BUS_FX2, PL_FX2_K3, pat.fx.fx2_k[2]) * 0.01f;
            float tone = (float)knob_val_u8(BUS_FX2, PL_FX2_K4, pat.fx.fx2_k[3]) * 0.01f;
            float mix  = pat.fx.fx2_muted ? 0.0f : (float)pat.fx.fx2_ret * 0.01f;
            draw_fx_reverb_fl(dec, damp * 0.65f, 1.0f - tone * 0.85f, diff, 0.72f, mix,
                              g_fviz.fx2_env_in, g_fviz.fx2_env);
        }

        static const char *const RLBL[4] = { "DECAY", "DAMP", "DIFF", "TONE" };
        for (i = 0; i < 4; i++) {
            int32_t kv = knob_val_u8(BUS_FX2, (uint8_t)(PL_FX2_K1 + i), pat.fx.fx2_k[i]);
            fmt_u_suf(kv, "%", v[i]);
            draw_dial(34 + i * 57, 193, 15, (float)kv * 0.01f, 0, RLBL[i], v[i],
                      knob_col_for(BUS_FX2, (uint8_t)(PL_FX2_K1 + i)));
        }
        return;
    }

    /* BUS_FX1 (Send A) */
    {
        char rtxt[12];
        if (pat.fx.fx1_muted) str_set(rtxt, "MUTED");
        else if (pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page) str_set(rtxt, "2/2");
        else if (pat.fx.fx1_algo == FXA_SAP) str_set(rtxt, SAP_S[pat.fx.fx1_sub % 5u]);
        else if (pat.fx.fx1_algo == FXA_CLOUDY) str_set(rtxt, CLD_S[pat.fx.fx1_sub & 1u]);
        else if (pat.fx.fx1_algo == FXA_BEADY) str_set(rtxt, BDY_S[pat.fx.fx1_sub % 3u]);
        else { str_set(rtxt, "RET "); fmt_u_suf(pat.fx.fx1_ret, "%", rtxt + 4); }
        draw_header("FX1", FXA_NAMES[pat.fx.fx1_algo], rtxt, pat.fx.fx1_muted ? FL_YELLOW : FL_WHITE);
    }

    fx_viz_tick_phases();
    {
        float k0 = (float)knob_val_u8(BUS_FX1, PL_FX1_K1, pat.fx.fx1_k[0]) * 0.01f;
        float k1 = (float)knob_val_u8(BUS_FX1, PL_FX1_K2, pat.fx.fx1_k[1]) * 0.01f;
        float k2 = (float)knob_val_u8(BUS_FX1, PL_FX1_K3, pat.fx.fx1_k[2]) * 0.01f;
        float k3 = (float)knob_val_u8(BUS_FX1, PL_FX1_K4, pat.fx.fx1_k[3]) * 0.01f;
        float ret_a = pat.fx.fx1_muted ? 0.0f : (float)pat.fx.fx1_ret * 0.01f;

        if (pat.fx.fx1_algo == FXA_TAPE_DLY) {
            float wear = (float)pat.fx.fx1_p2[3] * 0.01f;
            draw_fx_tape_delay_fl(k0, k1, k2, k3, wear, glo.tempo_bpm,
                                  g_fviz.fx1_env_in, g_fviz.fx1_env);
        } else if (pat.fx.fx1_algo == FXA_PING_PONG) {
            draw_fx_pingpong_fl(k0, k1, k2, 0.5f + k3 * 0.5f, glo.tempo_bpm, g_fviz.fx1_env);
        } else if (pat.fx.fx1_algo == FXA_BEADY) {
            draw_fx_beads_fl(k0, k1, k2, k3, ret_a, g_fviz.fx1_env_in, g_fviz.fx1_env);
        } else if (pat.fx.fx1_algo == FXA_CLOUDY) {
            if (pat.fx.fx1_sub & 1u)
                draw_fx_cloudy_loop_fl(k0, k1, k2, k3, g_fviz.fx1_env_in, g_fviz.fx1_env);
            else
                draw_fx_cloudy_stretch_fl(k0, k1, k2, g_fviz.fx1_env_in, g_fviz.fx1_env);
        } else if (pat.fx.fx1_algo == FXA_TRYAD) {
            float env = fm_clampf(g_fviz.fx1_env * 4.5f, 0.0f, 1.0f);
            (void)pv_begin_frame(0, 0, 0);
            draw_tryad_viz(k0, k1, k2, k3, ret_a * 0.85f, (float)(pat.fx.fx1_sub % 5u) * 0.25f, env, 1);
        } else {
            uint8_t sm = (uint8_t)(pat.fx.fx1_sub % 5u);
            float hit = fm_clampf((g_fviz.fx1_env + g_fviz.fx1_env_in) * 3.5f, 0.0f, 1.0f);
            float t = fx_wet_phase[0] + fx_in_phase[0] * 0.35f;
            const sap_state_t *sap = (const sap_state_t *)fx_sap_state_ptr();
            draw_sap_viz(sm, sap, t, k0, k1, k2, k3, hit);
        }
    }

    static const char *const F1L[4] = { "TIME", "FDBK", "TONE", "SAT" };
    static const char *const F1P2[4] = { "SPEED", "WIDTH", "FREEZE", "WOW" };
    static const char *const BDL[4] = { "TIME", "SIZE", "DENS", "FDBK" };
    const char *const *lbls = (pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page) ? F1P2 :
                              ((pat.fx.fx1_algo == FXA_BEADY || pat.fx.fx1_algo == FXA_CLOUDY) ? BDL : F1L);
    for (i = 0; i < 4; i++) {
        int32_t kv = (pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page)
                   ? (int32_t)pat.fx.fx1_p2[i]
                   : knob_val_u8(BUS_FX1, (uint8_t)(PL_FX1_K1 + i), pat.fx.fx1_k[i]);
        if (pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page && i == 2)
            str_set(v[i], kv >= 50 ? "ON" : "OFF");
        else
            fmt_u_suf(kv, "%", v[i]);
        draw_dial(34 + i * 57, 193, 15, (float)kv * 0.01f, 0, lbls[i], v[i],
                  (pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page) ? FL_ORANGE : knob_col_for(BUS_FX1, (uint8_t)(PL_FX1_K1 + i)));
    }
}

static void draw_screen_chro(void)
{
    char badge[6], oct[8];
    uint32_t held = plat_keys();
    int i;
    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(oct, "OCT ");
    fmt_signed(chro_oct, "", oct + 4);
    draw_header(badge, "CHROMATIC", oct, FL_YELLOW);

    /* Clean 16-white + 11-black 27-key strip */
    for (i = 0; i < 16; i++) {
        int32_t kx = 12 + i * 13;
        int on = (held & (1u << WHITE_KEYS[i])) != 0u;
        if (on) cv_rect(kx, 72, 11, 72, FL_YELLOW);
        else outline(kx, 72, 11, 72, C_GRAY);
    }
    for (i = 0; i < 11; i++) {
        int32_t wi = (int32_t)BLACK_KEYS[i];
        int w;
        for (w = 15; w >= 0; w--) if ((int32_t)WHITE_KEYS[w] < wi) break;
        int32_t bx = 12 + w * 13 + 7;
        int on = (held & (1u << BLACK_KEYS[i])) != 0u;
        cv_rect(bx, 72, 9, 44, on ? FL_ORANGE : C_BLACK);
        outline(bx, 72, 9, 44, on ? FL_YELLOW : FL_ORANGE_DIM);
    }
    cv_text(12, 168, &FONT_XS, MCH_NAMES[pat.trk[last_trk].machine], FL_WHITE);
    cv_text(12, 188, &FONT_XS, "ARP TO RETURN TO STEP GRID", C_GRAY);
}

static void draw_screen_save(void)
{
    static const char *const ACTS[4] = { "LOAD", "SAVE", "FACTORY", "CLEAR" };
    int i;
    draw_header("MEM", ACTS[save_act], "SAVE=OK", FL_YELLOW);
    for (i = 0; i < N_FACTORY_PATS; i++) {
        int32_t y = 48 + i * 26;
        int on = (i == (int)save_sel);
        char row[20];
        row[0] = 'P'; row[1] = '0'; row[2] = (char)('1' + i); row[3] = ' '; row[4] = 0;
        if (i == 0) str_append(row, "SOLAR DUB");
        else if (i == 1) str_append(row, "SILKY JAZZ");
        else if (i == 2) str_append(row, "LXR ACID");
        else str_append(row, "DRIFT RAIN");
        if (on) cv_rect(10, y, 220, 22, FL_ORANGE);
        cv_text(16, y + 3, &FONT_S, row, on ? C_BLACK : FL_WHITE);
    }
    cv_text(12, 194, &FONT_XS, "PRESET/SEL: SLOT   ALGO: ACT", C_GRAY);
    cv_text(12, 212, &FONT_XS, "TAP SAVE: EXEC   HOLD: QUICK", C_GRAY);
}

static void draw_glo_perf_panel(void)
{
    char c1[8], c2[8], pk[8], lt[8], ar[12], bld[10], sb[8];
    fmt_u_suf((int32_t)(prof_voice_q8 >> 8), "%", c1);
    fmt_u_suf((int32_t)(prof_fx_q8 >> 8), "%", c2);
    fmt_u_suf((int32_t)prof_peak_pct, "%", pk);
    itoa_dec((int32_t)prof_late, lt);
    itoa_dec(g_vviz.arena_used_kb, ar);
    str_append(ar, "/");
    { char tb[6]; itoa_dec(g_vviz.arena_total_kb, tb); str_append(ar, tb); str_append(ar, "K"); }
    itoa_dec((int32_t)g_sbank.count, sb);
    fmt_hex8(FM1B_BUILD, bld);

    cv_line(8, 152, 232, 152, C_LINE);
    cv_text(10,  158, &FONT_T, "CORE1", C_GRAY); cv_text(10,  171, &FONT_XS, c1, (prof_voice_q8 >> 8) > 90u ? FL_RED : FL_ORANGE);
    cv_text(64,  158, &FONT_T, "CORE2", C_GRAY); cv_text(64,  171, &FONT_XS, c2, (prof_fx_q8 >> 8) > 90u ? FL_RED : FL_ORANGE);
    cv_text(118, 158, &FONT_T, "PEAK",  C_GRAY); cv_text(118, 171, &FONT_XS, pk, prof_peak_pct > 90u ? FL_RED : FL_YELLOW);
    cv_text(172, 158, &FONT_T, "LATE",  C_GRAY); cv_text(172, 171, &FONT_XS, lt, prof_late ? FL_RED : C_GRAY);

    cv_text(10,  194, &FONT_T, "ARENA", C_GRAY); cv_text(10,  207, &FONT_XS, ar, FL_WHITE);
    cv_text(86,  194, &FONT_T, "SMPL",  C_GRAY); cv_text(86,  207, &FONT_XS, sb, FL_WHITE);
    cv_text(142, 194, &FONT_T, "DEV",   C_GRAY); cv_text(142, 207, &FONT_XS, bld, FL_WHITE);
    cv_text(10,  225, &FONT_T, "TURN K1-K4 OR ALGO TO RESET PEAK", C_DIM);
}

static void draw_screen_glo(void)
{
    int i;
    char val[16], sel_val[16];
    float sel_norm = 0.0f;
    sel_val[0] = 0;

    for (i = 0; i < N_GLO; i++) {
        int32_t y = 6 + i * 17;
        int on = (i == (int)glo_sel);
        float nv = 0.0f;
        if (on) outline(6, y - 1, 228, 17, FL_ORANGE);
        cv_text(12, y, &FONT_S, GLO_NAMES[i], on ? FL_ORANGE : FL_ORANGE_DIM);
        val[0] = 0;
        switch (i) {
        case GLO_CLOCK:
            str_set(val, glo.clock_src == 0 ? "INT" : (glo.clock_src == 1 ? "MIDI" : "TRS"));
            nv = (float)glo.clock_src * 0.5f;
            break;
        case GLO_LARGE_UI:
            str_set(val, glo.large_ui ? "ON" : "OFF");
            nv = (float)glo.large_ui;
            break;
        case GLO_MIDI_CH:
            if (glo.midi_ch == 0) str_set(val, "OMNI"); else fmt_u_suf(glo.midi_ch, "", val);
            nv = (float)glo.midi_ch / 16.0f;
            break;
        case GLO_PANIC:
            str_set(val, "TURN");
            break;
        case GLO_PERF:
            str_set(val, "VIEW");
            break;
        case GLO_SWING:
            fmt_u_suf(glo.swing, "%", val);
            nv = (float)(glo.swing - 50) / 25.0f;
            break;
        case GLO_TEMPO:
            fmt_u_suf(glo.tempo_bpm, " BPM", val);
            nv = (float)(glo.tempo_bpm - 40) / 200.0f;
            break;
        case GLO_VISUALS:
            str_set(val, glo.visuals ? "STILL" : "LIVE");
            nv = (float)glo.visuals;
            break;
        default: break;
        }
        if (val[0]) cv_text(228 - text_w(&FONT_S, val), y, &FONT_S, val, on ? FL_WHITE : C_GRAY);
        if (on) { str_set(sel_val, val); sel_norm = nv; }
    }

    /* Show PERF telemetry ONLY when PERF is selected (matches Crescent!) */
    if (glo_sel == GLO_PERF) {
        draw_glo_perf_panel();
    } else {
        char bld[10];
        fmt_hex8(FM1B_BUILD, bld);
        cv_line(8, 152, 232, 152, C_LINE);
        cv_text(12, 174, &FONT_S, GLO_NAMES[glo_sel], FL_ORANGE);
        cv_text(12, 198, &FONT_T, "FLARE DEV", C_GRAY);
        cv_text(12, 212, &FONT_XS, bld, C_DIM);
        draw_dial(198, 188, 16, sel_norm, 0, GLO_NAMES[glo_sel], sel_val, FL_ORANGE);
    }
}

static void draw_list_rows(const char *badge, const char *title,
                           const char *const *names, int count, int cur)
{
    enum { VIS = 8, ROW_H = 22 };
    int vis = count < VIS ? count : VIS;
    int top = cur - vis / 2;
    char cnt_txt[12], nb[6];
    int i;
    if (top < 0) top = 0;
    if (top + vis > count) top = count - vis;
    if (top < 0) top = 0;

    itoa_dec(cur + 1, cnt_txt);
    str_append(cnt_txt, "/");
    itoa_dec(count, nb);
    str_append(cnt_txt, nb);
    draw_header(badge, title, cnt_txt, FL_YELLOW);

    int32_t bar_w = count > VIS ? 216 : 224;
    for (i = 0; i < vis; i++) {
        int idx = top + i;
        int on = (idx == cur);
        int32_t ry = 38 + i * ROW_H;
        if (on) cv_rect(8, ry, bar_w, ROW_H - 2, FL_ORANGE);
        cv_text(14, ry + 2, &FONT_S, names[idx], on ? C_BLACK : FL_ORANGE_DIM);
    }

    /* Slim right-edge scrollbar when list exceeds 8 visible rows */
    if (count > VIS) {
        int32_t trk_y = 38, trk_h = VIS * ROW_H - 2;
        int32_t th = (trk_h * VIS) / count;
        if (th < 14) th = 14;
        int32_t ty = trk_y + ((trk_h - th) * top) / (count - VIS);
        cv_rect(229, trk_y, 3, trk_h, C_LINE);
        cv_rect(229, ty,    3, th,    FL_ORANGE);
    }
}

static void draw_hot_list(void)
{
    static const char *const RINGY_SUBS[4] = { "FM VOICE", "MODAL", "STRING", "SYMPATH" };
    static const char *const BODY_SUBS[5]  = { "ICE", "METAL", "CRYSTAL", "GLASS", "WOOD" };
    static const char *const SAP_SUBS[5]   = { "LATEX", "WOUND", "CONE", "SLICE", "BURL" };
    static const char *const CLD_SUBS[2]   = { "STRETCH", "LOOP" };
    static const char *const BDY_SUBS[3]   = { "1X", "+1 OCT", "-1 OCT" };
    const track_cfg_t *c = &pat.trk[last_trk];
    char tb[6];
    tb[0] = 'T'; tb[1] = (char)('1' + last_trk); tb[2] = 0;

    switch (hot_list) {
    case HL_MCH:
        draw_list_rows(tb, "MACHINE", MCH_NAMES, N_MCH, (int)c->machine);
        break;
    case HL_SAMPLE: {
        const char *snames[32];
        int n = (int)(g_sbank.count > 32u ? 32u : g_sbank.count), i;
        for (i = 0; i < n; i++) snames[i] = sample_bank_name(&g_sbank, (uint32_t)i);
        if (n > 0) draw_list_rows(tb, "SAMPLE", snames, n, (int)(c->sub % (uint8_t)n));
        break;
    }
    case HL_RINGY_SUB: {
        static const uint8_t RMAP[4] = { 1, 2, 3, 0 }; /* map internal 0=MODAL..3=FM to alpha display */
        draw_list_rows(tb, "RINGY", RINGY_SUBS, 4, (int)RMAP[c->sub & 3u]);
        break;
    }
    case HL_BODY_SUB:
        draw_list_rows(tb, c->machine == MCH_DRYAD ? "MATERIAL" : "BODY", BODY_SUBS, 5, (int)(c->sub % 5u));
        break;
    case HL_EMODE:
        draw_list_rows(tb, "AMP ENV", EMODE_NAMES, N_EMODE, (int)c->env_mode);
        break;
    case HL_FLT:
        draw_list_rows(tb, "FILTER", FLT_NAMES, N_FLT, (int)c->flt_type);
        break;
    case HL_BARK:
        draw_list_rows(tb, "BARK FX", BARK_NAMES, N_BARK, (int)c->bark_mode);
        break;
    case HL_LFO_WAVE:
        draw_list_rows(tb, "LFO WAVE", LW_NAMES, N_LW, (int)c->lfo_wave);
        break;
    case HL_LFO_DEST:
        draw_list_rows(tb, "LFO DEST", LDEST_NAMES, N_LDEST, (int)c->lfo_dest);
        break;
    case HL_FX1:
        draw_list_rows("FX1", "SEND A", FXA_NAMES, N_FXA, (int)pat.fx.fx1_algo);
        break;
    case HL_FX1_SUB:
        if (pat.fx.fx1_algo == FXA_SAP)
            draw_list_rows("FX1", "SAP MODE", SAP_SUBS, 5, (int)(pat.fx.fx1_sub % 5u));
        else if (pat.fx.fx1_algo == FXA_CLOUDY)
            draw_list_rows("FX1", "CLOUDY", CLD_SUBS, 2, (int)(pat.fx.fx1_sub & 1u));
        else if (pat.fx.fx1_algo == FXA_BEADY)
            draw_list_rows("FX1", "BEADY", BDY_SUBS, 3, (int)(pat.fx.fx1_sub % 3u));
        else
            draw_list_rows("FX1", "TRYAD", BODY_SUBS, 5, (int)(pat.fx.fx1_sub % 5u));
        break;
    case HL_FX2:
        draw_list_rows("FX2", "REVERB", FXB_NAMES, N_FXB, (int)pat.fx.fx2_algo);
        break;
    case HL_SC:
        draw_list_rows("MST", "SIDECHAIN", SC_NAMES, N_SC, (int)pat.fx.mst_sc_src);
        break;
    case HL_MDRV:
        draw_list_rows("MST", "DRIVE", MDRV_NAMES, N_MDRV, (int)pat.fx.mst_drv_type);
        break;
    default:
        break;
    }
}

void app_input_only(void)
{
    handle_inputs();
    update_leds();
}

void app_frame(void)
{
    uint32_t now = plat_ms();
    handle_inputs();
    update_leds();

    if (hot_list != HL_NONE && now >= hot_list_until) {
        hot_list = HL_NONE;
    }

    cv_begin(240, 240, C_BLACK);
    if (now - boot_ms < 1400u) {
        draw_flare_logo();
    } else if (hot_list != HL_NONE) {
        draw_hot_list();
    } else {
        switch (screen) {
        case SCR_HOME: draw_screen_home(); break;
        case SCR_EDIT: draw_screen_edit(); break;
        case SCR_ENV:  draw_screen_env();  break;
        case SCR_FLT:  draw_screen_flt();  break;
        case SCR_TFX:  draw_screen_tfx();  break;
        case SCR_LFO:  draw_screen_lfo();  break;
        case SCR_SEQ:  draw_screen_seq();  break;
        case SCR_FX:   draw_screen_fx();   break;
        case SCR_CHRO: draw_screen_chro(); break;
        case SCR_SAVE: draw_screen_save(); break;
        case SCR_GLO:  draw_screen_glo();  break;
        default:       draw_screen_home(); break;
        }
        if (now < toast_until) {
            int32_t w = text_w(&FONT_S, toast_msg) + 16;
            cv_rect((240 - w) / 2, 108, w, 24, FL_ORANGE);
            cv_text((240 - text_w(&FONT_S, toast_msg)) / 2, 112, &FONT_S, toast_msg, C_BLACK);
        }
    }
    cv_blit(0, 0);
}

static int fl_str_eq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static int list_is_alpha(const char *const *names, int start, int count)
{
    int i;
    for (i = start; i + 1 < count; i++) {
        const char *a = names[i];
        const char *b = names[i + 1];
        while (*a && *b && *a == *b) { a++; b++; }
        if ((unsigned char)*a >= (unsigned char)*b) return 0;
    }
    return 1;
}

/* ---------------------------------------------------------- Host Test Hooks --- */
int app_expect(const char *what, int *got)
{
    if (fl_str_eq(what, "screen"))     { *got = (int)screen; return 1; }
    if (fl_str_eq(what, "track"))      { *got = (int)sel_bus; return 1; }
    if (fl_str_eq(what, "kmode"))      { *got = (int)kmode; return 1; }
    if (fl_str_eq(what, "chro"))       { *got = (int)chro_mode; return 1; }
    if (fl_str_eq(what, "playing"))    { *got = (int)seq_running; return 1; }
    if (fl_str_eq(what, "page"))       { *got = (int)step_page; return 1; }
    if (fl_str_eq(what, "seq_len"))    { *got = (int)active_lane_len(sel_bus); return 1; }
    if (fl_str_eq(what, "samples"))    { *got = (int)g_sbank.count; return 1; }
    if (fl_str_eq(what, "tempo"))      { *got = (int)glo.tempo_bpm; return 1; }
    if (fl_str_eq(what, "muted0"))     { *got = (int)pat.trk[0].muted; return 1; }
    if (fl_str_eq(what, "machine0"))   { *got = (int)pat.trk[0].machine; return 1; }
    if (fl_str_eq(what, "bark_mode0")) { *got = (int)pat.trk[0].bark_mode; return 1; }
    if (fl_str_eq(what, "fx1_algo"))   { *got = (int)pat.fx.fx1_algo; return 1; }
    if (fl_str_eq(what, "sc_src"))     { *got = (int)pat.fx.mst_sc_src; return 1; }
    if (fl_str_eq(what, "step0_on"))   { *got = (pat.steps[sel_bus][0].flags & SF_TRIG) != 0; return 1; }
    if (fl_str_eq(what, "step0_plock")){ *got = plock_step_has(&pat, sel_bus, 0); return 1; }
    if (fl_str_eq(what, "hot_list"))   { *got = (int)hot_list; return 1; }
    if (fl_str_eq(what, "glo_sel"))    { *got = (int)glo_sel; return 1; }
    if (fl_str_eq(what, "nan_cnt"))    { *got = (int)dbg_nan_cnt; return 1; }
    if (fl_str_eq(what, "max_steps_blk")) { *got = (int)dbg_max_steps_blk; return 1; }
    if (fl_str_eq(what, "menus_alpha")) {
        *got = list_is_alpha(MCH_NAMES, 0, N_MCH)
            && list_is_alpha(EMODE_NAMES, 0, N_EMODE)
            && list_is_alpha(FLT_NAMES, 0, N_FLT)
            && list_is_alpha(BARK_NAMES, 0, N_BARK)
            && list_is_alpha(LW_NAMES, 0, N_LW)
            && list_is_alpha(LMODE_NAMES, 0, N_LMODE)
            && list_is_alpha(LDEST_NAMES, 1, N_LDEST)
            && list_is_alpha(FXA_NAMES, 0, N_FXA)
            && list_is_alpha(FXB_NAMES, 0, N_FXB)
            && list_is_alpha(MDRV_NAMES, 0, N_MDRV)
            && list_is_alpha(SC_NAMES, 1, N_SC)
            && list_is_alpha(GLO_NAMES, 0, N_GLO);
        return 1;
    }
    return 0;
}
