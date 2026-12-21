/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#include "app.h"
#include "colors.h"
#include "state.h"
#include "voice.h"
#include "fx.h"
#include "logo_data.h"
#include "fastmath.h"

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
static uint8_t  kmode        = KMODE_PLAY;/* PLAY / SEL / MUTE (cycled by B_SEL) */
static uint8_t  chro_mode    = 0u;        /* 1 = all 27 keys chromatic piano (toggled by B_ARP) */
static int8_t   chro_oct     = 0;         /* -3..+3 octave offset in CHRO mode */
static uint8_t  step_page    = 0u;        /* 0..7 (pages 1..8 -> up to 128 steps) */
static uint8_t  env_page     = 0u;        /* 0 = Cutoff/Reso/Decay/Drive, 1 = FltEnv/Atk/Choke/Sub */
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
    HL_FLT,
    HL_DRV,
    HL_LFO_WAVE,
    HL_LFO_DEST,
    HL_FX1,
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
static volatile uint32_t prof_voice_q8 = 0u, prof_fx_q8 = 0u, prof_peak_pct = 0u, prof_late = 0u;
static volatile uint32_t fx_job_ticks = 0u;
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
#define STATE_MAGIC 0x31544C46u /* "FLT1" */
#define GLO_MAGIC   0x31474C46u /* "FLG1" */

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

/* ---------------------------------------------------------- Core 2 FX Job --- */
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
    glo.bright = 80u;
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

    /* Drain UI triggers / kit switches / panics strictly inside the audio ISR (zero races!) */
    drain_ui_events();
    poll_midi_in();
    if (backup_hold) {
        for (i = 0; i < n; i++) { lr[2 * i] = 0; lr[2 * i + 1] = 0; }
        return;
    }

    prev_valid = (fx_n_snap[prev] == n);

    /* Launch Core 2 on the PREVIOUS block's FX + Master Bus in parallel with Core 1 voices!
     * (Exact Crescent handoff contract: Core 2 starts here and ALWAYS completes before return.) */
    if (prev_valid && fx_two_cores && plat_cpu2_on()) {
        handed = plat_cpu2_run(core2_fx_job, prev);
    }

    /* Core 1: advance sequencer & render 8 monophonic tracks into current buffer slot */
    t0 = plat_ticks24();
    dbg_steps_in_blk = 0u;
    seq_tick_block(n);
    if (dbg_steps_in_blk > dbg_max_steps_blk) dbg_max_steps_blk = dbg_steps_in_blk;
    voice_render_block(&pat, (int)last_trk,
                       buf_dry_l[fx_cur], buf_dry_r[fx_cur],
                       buf_sa_l[fx_cur],  buf_sa_r[fx_cur],
                       buf_sb_l[fx_cur],  buf_sb_r[fx_cur],
                       buf_sc[fx_cur], n);

    /* Snapshot FX/Master config (with any active FX1/FX2/Master lane P-locks) for next block */
    fx_snap[fx_cur] = pat.fx;
    if (seq_running) {
        apply_bus_plocks(&fx_snap[fx_cur], BUS_FX1,    trk_step[BUS_FX1]);
        apply_bus_plocks(&fx_snap[fx_cur], BUS_FX2,    trk_step[BUS_FX2]);
        apply_bus_plocks(&fx_snap[fx_cur], BUS_MASTER, trk_step[BUS_MASTER]);
    }
    fx_bpm_snap[fx_cur] = glo.tempo_bpm;
    fx_n_snap[fx_cur]   = n;
    tv = plat_ticks24() - t0;

    /* Finish Core 2 job (or fall back on Core 1 if Core 2 wasn't running / dropped it) */
    if (prev_valid) {
        if (!handed || plat_cpu2_wait() != 0) {
            core2_fx_job(prev);
        }
        for (i = 0; i < n; i++) {
            float l = buf_out_l[prev][i] * gain;
            float r = buf_out_r[prev][i] * gain;
            if (!(l == l)) { l = 0.0f; dbg_nan_cnt++; } else if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
            if (!(r == r)) { r = 0.0f; dbg_nan_cnt++; } else if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;
            lr[2 * i]     = (int32_t)(l * 8000000.0f);
            lr[2 * i + 1] = (int32_t)(r * 8000000.0f);
        }
    } else {
        /* Very first block after boot or panic: output clean silence while slot 0 primes */
        for (i = 0; i < n; i++) { lr[2 * i] = 0; lr[2 * i + 1] = 0; }
    }
    fx_cur ^= 1u;

    /* Performance telemetry for GLO PERF strip */
    {
        uint32_t budget = (uint32_t)((float)n * (float)PLAT_TICKS_PER_US * (1000000.0f / 44100.0f));
        if (budget) {
            uint32_t v_q8 = (uint32_t)((float)tv * 25600.0f / (float)budget);
            uint32_t f_q8 = (uint32_t)((float)fx_job_ticks * 25600.0f / (float)budget);
            prof_voice_q8 = (prof_voice_q8 * 15u + v_q8) >> 4;
            prof_fx_q8    = (prof_fx_q8    * 15u + f_q8) >> 4;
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
    GLO_BRIGHT = 0,
    GLO_CLOCK,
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
    "BRIGHT", "CLOCK", "LARGE UI", "MIDI CH", "PANIC", "PERF", "SWING", "TEMPO", "VISUALS"
};

static void handle_encoders(void)
{
    int32_t e_sel = plat_enc(EN_SELECT);
    int32_t e_alg = plat_enc(EN_ALGO);
    int32_t e_pre = plat_enc(EN_PRESET);
    int32_t e_k[4];
    int i;
    for (i = 0; i < 4; i++) e_k[i] = plat_enc(EN_K1 + i);

    /* PRESET encoder: queue pattern change on HOME/SEQ, or scroll GLO/SAVE */
    if (e_pre != 0) {
        if (screen == SCR_GLO) {
            glo_sel = (uint8_t)clamp((int32_t)glo_sel + e_pre, 0, N_GLO - 1);
        } else if (screen == SCR_SAVE) {
            save_sel = (uint8_t)clamp((int32_t)save_sel + e_pre, 0, N_FACTORY_PATS - 1);
        } else {
            int32_t np = clamp((int32_t)(queued_pat >= 0 ? queued_pat : cur_pat_idx) + e_pre, 0, N_FACTORY_PATS - 1);
            if (seq_running) {
                queued_pat = (int8_t)np;
            } else if ((uint8_t)np != cur_pat_idx) {
                cur_pat_idx = (uint8_t)np;
                ui_ev_push(UIEV_LOAD_FACTORY, cur_pat_idx, 0, 0u);
                dirty = 0u;
            }
            dismiss_hot_list();
        }
    }

    if (e_k[0] || e_k[1] || e_k[2] || e_k[3]) dismiss_hot_list();

    track_cfg_t *tc = &pat.trk[last_trk];

    if (screen == SCR_HOME) {
        if (e_alg != 0) {
            tc->machine = (uint8_t)((tc->machine + N_MCH + (e_alg > 0 ? 1 : -1)) % N_MCH);
            ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
            touch_hot_list(HL_MCH);
            dirty = 1u;
        }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_LEVEL,  &tc->level,  e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_s8_lockable(last_trk, PL_PAN,    &tc->pan,    e_k[1] * 2, -50, 50);
        if (e_k[2]) edit_u8_lockable(last_trk, PL_SEND_A, &tc->send_a, e_k[2] * 2, 0, 100);
        if (e_k[3]) edit_u8_lockable(last_trk, PL_SEND_B, &tc->send_b, e_k[3] * 2, 0, 100);
    } else if (screen == SCR_EDIT) {
        if (e_alg != 0) {
            tc->machine = (uint8_t)((tc->machine + N_MCH + (e_alg > 0 ? 1 : -1)) % N_MCH);
            ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
            touch_hot_list(HL_MCH);
            dirty = 1u;
        }
        if (e_sel != 0) {
            if (tc->machine == MCH_SAMPLE) {
                int32_t ns = (int32_t)(g_sbank.count ? g_sbank.count : 12u);
                uint8_t v = (uint8_t)((tc->sub + ns + (e_sel > 0 ? 1 : -1)) % ns);
                if (held_step >= 0) {
                    plock_set(&pat, last_trk, (uint8_t)held_step, PL_SUB, (int8_t)v);
                    held_step_plocked = 1u;
                } else {
                    tc->sub = v;
                }
                touch_hot_list(HL_SAMPLE);
                dirty = 1u;
            } else if (tc->machine == MCH_RINGY) {
                tc->sub = (uint8_t)((tc->sub + 4u + (e_sel > 0 ? 1 : -1)) % 4u);
                ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
                touch_hot_list(HL_RINGY_SUB);
                dirty = 1u;
            } else if (tc->machine == MCH_RAINS || tc->machine == MCH_DRYAD) {
                tc->sub = (uint8_t)((tc->sub + 5u + (e_sel > 0 ? 1u : 4u)) % 5u);
                touch_hot_list(HL_BODY_SUB);
                dirty = 1u;
            } else {
                dismiss_hot_list();
                edit_s8_lockable(last_trk, PL_TUNE, &tc->tune, e_sel, -24, 24);
            }
        }
        for (i = 0; i < 4; i++) {
            if (e_k[i]) edit_u8_lockable(last_trk, (uint8_t)(PL_K1 + i), &tc->k[i], e_k[i] * 2, 0, 100);
        }
    } else if (screen == SCR_ENV) {
        if (e_alg != 0) {
            tc->flt_type = (uint8_t)((tc->flt_type + N_FLT + (e_alg > 0 ? 1 : -1)) % N_FLT);
            touch_hot_list(HL_FLT);
            dirty = 1u;
        }
        if (e_sel != 0) {
            tc->drive_type = (uint8_t)((tc->drive_type + N_DRV + (e_sel > 0 ? 1 : -1)) % N_DRV);
            touch_hot_list(HL_DRV);
            dirty = 1u;
        }
        if (env_page == 0u) {
            if (e_k[0]) edit_u8_lockable(last_trk, PL_CUTOFF, &tc->cutoff, e_k[0] * 2, 0, 100);
            if (e_k[1]) edit_u8_lockable(last_trk, PL_RESO,   &tc->reso,   e_k[1] * 2, 0, 100);
            if (e_k[2]) edit_u8_lockable(last_trk, PL_DECAY,  &tc->decay,  e_k[2] * 2, 0, 100);
            if (e_k[3]) edit_u8_lockable(last_trk, PL_DRIVE,  &tc->drive,  e_k[3] * 2, 0, 100);
        } else {
            if (e_k[0]) { tc->flt_env = (uint8_t)clamp((int32_t)tc->flt_env + e_k[0] * 2, 0, 100); dirty = 1u; }
            if (e_k[1]) { tc->atk     = (uint8_t)clamp((int32_t)tc->atk     + e_k[1] * 2, 0, 100); dirty = 1u; }
            if (e_k[2]) { tc->choke   = (uint8_t)clamp((int32_t)tc->choke   + (e_k[2] > 0 ? 1 : -1), 0, 2); dirty = 1u; }
            if (e_k[3]) { edit_s8_lockable(last_trk, PL_TUNE, &tc->tune, e_k[3], -24, 24); }
        }
    } else if (screen == SCR_LFO) {
        if (e_alg != 0) { tc->lfo_wave = (uint8_t)((tc->lfo_wave + N_LW + (e_alg > 0 ? 1 : -1)) % N_LW); touch_hot_list(HL_LFO_WAVE); dirty = 1u; }
        if (e_sel != 0) { tc->lfo_dest = (uint8_t)((tc->lfo_dest + N_LDEST + (e_sel > 0 ? 1 : -1)) % N_LDEST); touch_hot_list(HL_LFO_DEST); dirty = 1u; }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_LFO_RATE,  &tc->lfo_rate,  e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_s8_lockable(last_trk, PL_LFO_DEPTH, &tc->lfo_depth, e_k[1] * 3, -100, 100);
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
            if (e_alg != 0) { pat.fx.fx2_algo = (uint8_t)((pat.fx.fx2_algo + N_FXB + (e_alg > 0 ? 1 : -1)) % N_FXB); touch_hot_list(HL_FX2); dirty = 1u; }
            if (e_sel != 0) { dismiss_hot_list(); pat.fx.fx2_ret  = (uint8_t)clamp((int32_t)pat.fx.fx2_ret + e_sel * 2, 0, 100); dirty = 1u; }
            for (i = 0; i < 4; i++)
                if (e_k[i]) edit_u8_lockable(BUS_FX2, (uint8_t)(PL_FX2_K1 + i), &pat.fx.fx2_k[i], e_k[i] * 2, 0, 100);
        } else if (sel_bus == BUS_MASTER) {
            if (e_alg != 0) { pat.fx.mst_sc_src   = (uint8_t)((pat.fx.mst_sc_src + N_SC + (e_alg > 0 ? 1 : -1)) % N_SC); touch_hot_list(HL_SC); dirty = 1u; }
            if (e_sel != 0) { pat.fx.mst_drv_type = (uint8_t)((pat.fx.mst_drv_type + N_MDRV + (e_sel > 0 ? 1 : -1)) % N_MDRV); touch_hot_list(HL_MDRV); dirty = 1u; }
            if (e_k[0]) edit_u8_lockable(BUS_MASTER, PL_MST_DRIVE,  &pat.fx.mst_drive,  e_k[0] * 2, 0, 100);
            if (e_k[1]) edit_u8_lockable(BUS_MASTER, PL_MST_THRESH, &pat.fx.mst_thresh, e_k[1] * 2, 0, 100);
            if (e_k[2]) edit_u8_lockable(BUS_MASTER, PL_MST_REL,    &pat.fx.mst_rel,    e_k[2] * 2, 0, 100);
            if (e_k[3]) edit_u8_lockable(BUS_MASTER, PL_MST_MIX,    &pat.fx.mst_mix,    e_k[3] * 2, 0, 100);
        } else {
            /* BUS_FX1 (Send A) */
            if (e_alg != 0) { pat.fx.fx1_algo = (uint8_t)((pat.fx.fx1_algo + N_FXA + (e_alg > 0 ? 1 : -1)) % N_FXA); fx1_page = 0u; touch_hot_list(HL_FX1); dirty = 1u; }
            if (e_sel != 0) { pat.fx.fx1_sub  = (uint8_t)((pat.fx.fx1_sub + 5u + (e_sel > 0 ? 1u : 4u)) % 5u); dirty = 1u; }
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
        int32_t d = e_k[3] ? e_k[3] : (e_k[0] ? e_k[0] : e_alg);
        if (d != 0) {
            switch (glo_sel) {
            case GLO_BRIGHT:   glo.bright = (uint8_t)clamp((int32_t)glo.bright + d * 5, 10, 100); break;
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

    /* Button navigation (zero shift!) */
    if (b_rise & (1u << B_HOME)) { screen = SCR_HOME; chro_mode = 0u; }
    if (b_rise & (1u << B_EDIT)) { screen = SCR_EDIT; chro_mode = 0u; }
    if (b_rise & (1u << B_ENV))  {
        if (screen == SCR_ENV) env_page ^= 1u;
        else { screen = SCR_ENV; env_page = 0u; }
        chro_mode = 0u;
    }
    if (b_rise & (1u << B_LFO))  { screen = SCR_LFO;  chro_mode = 0u; }
    if (b_rise & (1u << B_SEQ))  { screen = SCR_SEQ;  chro_mode = 0u; }
    if (b_rise & (1u << B_GLO))  { screen = SCR_GLO;  chro_mode = 0u; }
    if (b_rise & (1u << B_FX))   {
        if (screen == SCR_FX) {
            if (sel_bus == BUS_FX1 && pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page == 0u) {
                fx1_page = 1u;
            } else {
                fx1_page = 0u;
                sel_bus = (sel_bus == BUS_FX1) ? BUS_FX2 : ((sel_bus == BUS_FX2) ? BUS_MASTER : BUS_FX1);
            }
        } else {
            screen = SCR_FX;
            if (sel_bus < BUS_FX1) sel_bus = BUS_FX1;
            fx1_page = 0u;
        }
        chro_mode = 0u;
    }

    /* B_SEL: cycle Analog Rytm black-key modes (PLAY -> SEL -> MUTE) or confirm on SAVE screen */
    if (b_rise & (1u << B_SEL)) {
        if (screen == SCR_SAVE) {
            if (save_act == 0u) { ui_ev_push(UIEV_LOAD_FLASH, 0u, 0, 0u); show_toast("LOADED"); }
            else if (save_act == 1u) { save_to_flash(); }
            else if (save_act == 2u) { cur_pat_idx = save_sel; ui_ev_push(UIEV_LOAD_FACTORY, cur_pat_idx, 0, 0u); show_toast("FACTORY"); }
            else {
                memset(pat.steps[sel_bus], 0, sizeof(pat.steps[sel_bus]));
                plock_clear_lane(&pat, sel_bus);
                dirty = 1u; show_toast("CLEARED");
            }
        } else if (held_step >= 0) {
            plock_clear_step(&pat, sel_bus, (uint8_t)held_step);
            held_step_plocked = 1u;
            show_toast("LOCK CLR");
        } else {
            kmode = (uint8_t)((kmode + 1u) % N_KMODE);
        }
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

    /* B_SAVE: tap opens SAVE screen, long-press quick-saves (Crescent UX) */
    if (b_rise & (1u << B_SAVE)) { save_hold_t0 = now; save_long_fired = 0u; }
    if ((btns & (1u << B_SAVE)) && !save_long_fired && (now - save_hold_t0) >= 600u) {
        save_long_fired = 1u;
        save_to_flash();
    }
    if ((b_fall & (1u << B_SAVE)) && !save_long_fired) {
        screen = (screen == SCR_SAVE) ? SCR_HOME : SCR_SAVE;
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
                /* Automatically expand track length if paging past current length (smooth Elektron paging!) */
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
                            screen = SCR_FX;
                            fx1_page = 0u;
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
                            /* Plain tap toggles step trig on/off */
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
    if (screen == SCR_LFO)  b_led |= 1u << B_LFO;
    if (screen == SCR_SEQ)  b_led |= 1u << B_SEQ;
    if (screen == SCR_FX)   b_led |= 1u << B_FX;
    if (screen == SCR_GLO)  b_led |= 1u << B_GLO;
    if (screen == SCR_SAVE) b_led |= 1u << B_SAVE;
    if (chro_mode)          b_led |= 1u << B_ARP;
    if (seq_running)        b_led |= 1u << B_PLAY;
    if (live_rec)           b_led |= 1u << B_REC;
    if (kmode == KMODE_MUTE) b_led |= 1u << B_SEL;

    if (!chro_mode) {
        /* 11 Black key LEDs */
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
        /* 16 White key LEDs = steps on current page + live playhead blink */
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
        cv_text(cx - lw / 2, cy + r + 6, &FONT_T, label, C_GRAY);
    }
    if (valtxt) {
        int32_t vw = text_w(&FONT_XS, valtxt);
        cv_text(cx - vw / 2, cy + r + 18, &FONT_XS, valtxt, FL_WHITE);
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

static void draw_viz_rains(float k0, float k1, float k2, float k3, float peak, float t_s)
{
    int i;
    int32_t wy = 128;
    int nd = 4 + (int)(k3 * 7.0f);
    cv_line(14, wy, 226, wy, FL_ORANGE_DIM);
    for (i = 0; i < nd; i++) {
        uint32_t h = (uint32_t)(i * 2654435761u) ^ 0x5241494Eu;
        float u0 = (float)(h & 0xFFu) * (1.0f / 256.0f);
        float ph = t_s * (0.7f + k3 * 2.2f + (float)((h >> 8) & 7u) * 0.14f) + u0 * 5.0f;
        float f = ph - fm_floorf(ph);
        int32_t dx = 22 + (int32_t)(u0 * 196.0f);
        if (f < 0.62f) {
            float fy = f * (1.0f / 0.62f);
            int32_t y1 = 42 + (int32_t)(fy * (float)(wy - 42));
            int32_t len = 5 + (int32_t)((1.0f - k0) * 8.0f + k2 * 5.0f);
            int32_t y0 = y1 - len;
            if (y0 < 40) y0 = 40;
            cv_line(dx, y0, dx, y1, (i & 1) ? FL_ORANGE : FL_WHITE);
            cv_pset(dx, y1, FL_YELLOW);
        } else {
            float rf = (f - 0.62f) * (1.0f / 0.38f);
            int32_t rx = 4 + (int32_t)(rf * (18.0f + k1 * 18.0f + peak * 12.0f));
            int32_t ry = 2 + (rx >> 2);
            int32_t a, px = dx + rx, py = wy;
            uint16_t rc = rf < 0.45f ? FL_YELLOW : FL_ORANGE_DIM;
            for (a = 1; a <= 16; a++) {
                float rad = (float)a * (FM_TWO_PI / 16.0f);
                int32_t sx = clamp(dx + (int32_t)(fm_cosf(rad) * (float)rx), 12, 228);
                int32_t sy = clamp(wy + (int32_t)(fm_sinf(rad) * (float)ry), 42, 146);
                cv_line(px, py, sx, sy, rc);
                px = sx; py = sy;
            }
        }
    }
}

static void draw_viz_swarmz(float k0, float k1, float k2, float k3, float peak, float t_s)
{
    /* Crescent SWARMZ: 8 stacked harmonic/saw voices fanning out with SPREAD & XMOD */
    int v, i;
    float spread = 4.0f + k1 * 34.0f;
    float morph = k2;
    float chaos = k3;
    for (v = 0; v < 8; v++) {
        float u = ((float)v - 3.5f) / 3.5f;
        int32_t by = 94 + (int32_t)(u * spread);
        float freq = 1.5f + (float)v * (0.25f + morph * 0.65f);
        float amp = (6.0f + (1.0f - fm_fabsf(u) * 0.55f) * (14.0f + peak * 16.0f));
        uint16_t col = (v == 3 || v == 4) ? (peak > 0.06f ? FL_YELLOW : FL_ORANGE)
                     : ((v == 2 || v == 5) ? FL_ORANGE : FL_ORANGE_DIM);
        int32_t px = 16, py = by;
        for (i = 0; i <= 36; i++) {
            float x01 = (float)i * (1.0f / 36.0f);
            float ph = x01 * freq + t_s * (0.4f + k0 * 1.4f) + (float)v * 0.37f;
            float pf = ph - fm_floorf(ph);
            float saw = 2.0f * pf - 1.0f;
            float sn = fm_sinf(ph * FM_TWO_PI);
            float w = saw * (1.0f - k0) + sn * k0;
            if (chaos > 0.05f) w += 0.35f * chaos * fm_sinf(w * 4.5f + t_s * 3.0f);
            float env = fm_sinf(x01 * FM_PI);
            int32_t sx = 16 + (i * 208) / 36;
            int32_t sy = clamp(by - (int32_t)(w * amp * env), 42, 146);
            if (i > 0) cv_line(px, py, sx, sy, col);
            px = sx; py = sy;
        }
    }
}

static void draw_viz_riftia(float k0, float k1, float k2, float k3, float peak, float t_s)
{
    /* Crescent RIFTIA: deep-sea harmonic vent tubes with rising spectral plumes */
    int t;
    cv_line(16, 142, 224, 142, FL_ORANGE_DIM);
    for (t = 0; t < 12; t++) {
        float u = (float)t / 11.0f;
        int32_t cx = 24 + (int32_t)(u * 192.0f);
        float odd_w = (t & 1) ? (0.45f + k1 * 0.55f) : (1.0f - k1 * 0.45f);
        float h = (18.0f + (1.0f - u * 0.45f) * 62.0f * odd_w) * (0.65f + 0.35f * k0 + peak * 0.35f);
        float sway = fm_sinf(t_s * (1.5f + k3 * 3.0f) + (float)t * (0.6f + k2)) * (2.0f + k3 * 8.0f);
        int32_t y1 = 142;
        int32_t y0 = clamp(y1 - (int32_t)h, 44, 136);
        int32_t tx = clamp(cx + (int32_t)sway, 16, 224);
        uint16_t col = (t % 3 == 0) ? FL_ORANGE : FL_ORANGE_DIM;
        cv_line(cx - 2, y1, tx - 1, y0, col);
        cv_line(cx + 2, y1, tx + 1, y0, col);
        cv_rect(tx - 2, y0 - 2, 5, 4, peak > 0.06f ? FL_YELLOW : FL_ORANGE);
    }
}

static void draw_viz_coupled(int is_tryad, float k0, float k1, float k2, float k3, float peak, float t_s)
{
    /* Crescent DRYAD (2-body) / TRYAD (3-body) coupled resonators + vibrating tension links */
    int32_t nx[3], ny[3], nr[3];
    int nb = is_tryad ? 3 : 2;
    int b, j, a;
    if (!is_tryad) {
        int32_t sep = 46 - (int32_t)(k0 * 14.0f);
        nx[0] = 120 - sep; ny[0] = 94; nr[0] = 24 + (int32_t)(k3 * 8.0f);
        nx[1] = 120 + sep; ny[1] = 94; nr[1] = 20 + (int32_t)((1.0f - k2) * 10.0f);
    } else {
        int32_t rad = 36 - (int32_t)(k0 * 8.0f);
        for (b = 0; b < 3; b++) {
            float ang = -FM_PI * 0.5f + (float)b * (FM_TWO_PI / 3.0f) + t_s * 0.18f;
            nx[b] = 120 + (int32_t)(fm_cosf(ang) * (float)rad * 1.35f);
            ny[b] = 98  + (int32_t)(fm_sinf(ang) * (float)rad * 0.85f);
            nr[b] = 16 + (int32_t)((b == 0 ? k3 : (1.0f - k2)) * 7.0f);
        }
    }
    /* Vibrating coupling bridges */
    for (b = 0; b < nb; b++) {
        for (j = b + 1; j < nb; j++) {
            int32_t px = nx[b], py = ny[b];
            for (a = 1; a <= 16; a++) {
                float u = (float)a * (1.0f / 16.0f);
                float vib = fm_sinf(u * FM_PI) * fm_sinf(u * 14.0f + t_s * 9.0f) * (2.0f + k0 * 9.0f + peak * 10.0f);
                int32_t sx = nx[b] + (int32_t)((float)(nx[j] - nx[b]) * u);
                int32_t sy = ny[b] + (int32_t)((float)(ny[j] - ny[b]) * u + vib);
                cv_line(px, py, sx, sy, peak > 0.05f ? FL_YELLOW : FL_ORANGE_DIM);
                px = sx; py = sy;
            }
        }
    }
    /* Resonator rings */
    for (b = 0; b < nb; b++) {
        int32_t r = nr[b] + (int32_t)(peak * 5.0f);
        int32_t px = nx[b] + r, py = ny[b];
        uint16_t rc = (b == 0) ? FL_ORANGE : (peak > 0.06f ? FL_YELLOW : FL_ORANGE);
        for (a = 1; a <= 24; a++) {
            float ang = (float)a * (FM_TWO_PI / 24.0f);
            float rip = 1.0f + (k1 * 0.14f + peak * 0.12f) * fm_sinf(ang * 4.0f + t_s * 5.0f);
            int32_t sx = nx[b] + (int32_t)(fm_cosf(ang) * (float)r * rip);
            int32_t sy = ny[b] + (int32_t)(fm_sinf(ang) * (float)r * rip);
            cv_line(px, py, sx, sy, rc);
            px = sx; py = sy;
        }
        cv_rect(nx[b] - 2, ny[b] - 2, 5, 5, FL_WHITE);
    }
}

static void draw_viz_ringy(uint8_t sub, float k0, float k1, float k2, float peak, float t_s)
{
    /* Crescent RINGY: 3D planetary rings (Modal/FM) or taut vibrating strings (String/Sympath) */
    int s, i;
    if (sub == 1u || sub == 2u) {
        int ns = (sub == 2u) ? 5 : 3;
        cv_rect(20, 50, 4, 88, FL_ORANGE_DIM);
        cv_rect(216, 50, 4, 88, FL_ORANGE_DIM);
        for (s = 0; s < ns; s++) {
            int32_t by = 58 + (s * 72) / (ns - 1);
            int32_t px = 24, py = by;
            for (i = 1; i <= 32; i++) {
                float u = (float)i * (1.0f / 32.0f);
                float vib = fm_sinf(u * FM_PI) * fm_sinf(u * FM_PI * (1.0f + (float)s) + t_s * 12.0f)
                          * (1.5f + peak * 16.0f * (0.4f + k2 * 0.6f));
                int32_t sx = 24 + (i * 192) / 32;
                int32_t sy = by + (int32_t)vib;
                cv_line(px, py, sx, sy, (s == 0 && peak > 0.05f) ? FL_YELLOW : FL_ORANGE);
                px = sx; py = sy;
            }
        }
    } else {
        /* 3D planetary orbits around central Flare sun */
        static const float TILT_K[5] = { 0.05f, 0.78f, -0.88f, 0.42f, -0.55f };
        static const float SPD[5]    = { 1.4f, -0.95f, 0.72f, -0.52f, 0.36f };
        int no = 2 + (int)(k1 * 3.0f);
        float tilt_amp = 0.08f + k0 * 1.15f;
        cv_rect(117, 91, 7, 7, FL_ORANGE);
        cv_rect(119, 93, 3, 3, peak > 0.05f ? FL_YELLOW : FL_WHITE);
        for (s = 0; s < no; s++) {
            float rad = 22.0f + (float)s * 16.0f;
            float inc = TILT_K[s] * tilt_amp;
            float ci = fm_cosf(inc), si = fm_sinf(inc);
            int32_t px = 0, py = 0;
            for (i = 0; i <= 28; i++) {
                float a = (float)i * (FM_TWO_PI / 28.0f);
                float x0 = rad * fm_cosf(a), z0 = rad * fm_sinf(a);
                float y1 = -z0 * si, z1 = z0 * ci;
                float y2 = y1 * 0.94f + z1 * 0.34f;
                int32_t sx = clamp(120 + (int32_t)x0, 14, 226);
                int32_t sy = clamp(94  + (int32_t)y2, 42, 146);
                if (i > 0) cv_line(px, py, sx, sy, z1 >= 0.0f ? FL_ORANGE : FL_ORANGE_DIM);
                px = sx; py = sy;
            }
            float pa = t_s * SPD[s] * (0.4f + k2 * 2.0f) + (float)s * 1.4f;
            float x0 = rad * fm_cosf(pa), z0 = rad * fm_sinf(pa);
            float y1 = -z0 * si, z1 = z0 * ci;
            int32_t psx = clamp(120 + (int32_t)x0, 14, 226);
            int32_t psy = clamp(94  + (int32_t)(y1 * 0.94f + z1 * 0.34f), 42, 146);
            cv_rect(psx - 1, psy - 1, 3, 3, peak > 0.05f ? FL_YELLOW : FL_WHITE);
        }
    }
}

static void draw_screen_edit(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], vt[4][10];
    int i;
    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    if (c->machine == MCH_SAMPLE) {
        str_set(title, sample_bank_name(&g_sbank, c->sub));
        refresh_sample_viz(c->sub);
    } else {
        str_set(title, MCH_NAMES[c->machine]);
    }
    draw_header(badge, title, KMODE_NAMES[kmode], kmode == KMODE_MUTE ? FL_YELLOW : C_GRAY);

    float k0 = (float)knob_val_u8(last_trk, PL_K1, c->k[0]) * 0.01f;
    float k1 = (float)knob_val_u8(last_trk, PL_K2, c->k[1]) * 0.01f;
    float k2 = (float)knob_val_u8(last_trk, PL_K3, c->k[2]) * 0.01f;
    float k3 = (float)knob_val_u8(last_trk, PL_K4, c->k[3]) * 0.01f;
    float pk = g_vviz.peak[last_trk];
    float t_s = glo.visuals ? 0.0f : (float)(plat_ms() % 60000u) * 0.001f;

    /* Generous Crescent-inspired pure-wireframe live visual in Flare palette */
    if (c->machine == MCH_SAMPLE) {
        cv_line(14, 96, 226, 96, C_LINE);
        int32_t st_x = 14 + ((int32_t)c->k[1] * 106) / 100;
        int32_t dec_bin = 8 + ((int32_t)c->k[2] * 56) / 100;
        for (i = 0; i < 64; i++) {
            int32_t sx = 14 + (i * 212) / 63;
            int32_t h = ((int32_t)smpl_viz_env[i] * 46) / 255;
            if (h < 1) h = 1;
            uint16_t col = (i <= dec_bin) ? FL_ORANGE : FL_ORANGE_DIM;
            cv_line(sx, 96 - h, sx, 96 + h, col);
        }
        cv_line(st_x, 48, st_x, 144, pk > 0.04f ? FL_YELLOW : FL_WHITE);
    } else if (c->machine == MCH_RAINS) {
        draw_viz_rains(k0, k1, k2, k3, pk, t_s);
    } else if (c->machine == MCH_SWARMZ) {
        draw_viz_swarmz(k0, k1, k2, k3, pk, t_s);
    } else if (c->machine == MCH_RIFTIA) {
        draw_viz_riftia(k0, k1, k2, k3, pk, t_s);
    } else if (c->machine == MCH_DRYAD || c->machine == MCH_TRYAD) {
        draw_viz_coupled(c->machine == MCH_TRYAD, k0, k1, k2, k3, pk, t_s);
    } else if (c->machine == MCH_RINGY) {
        draw_viz_ringy(c->sub, k0, k1, k2, pk, t_s);
    } else {
        cv_line(14, 96, 226, 96, C_LINE);
        int32_t px = 14, py = 96;
        for (i = 0; i < 64; i++) {
            int32_t sx = 14 + (i * 212) / 63;
            int32_t sy = 96 - (int32_t)(g_vviz.wave[i] * 46.0f);
            if (sy < 44) sy = 44;
            if (sy > 148) sy = 148;
            if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
            px = sx; py = sy;
        }
        if (pk > 0.05f) {
            cv_line(14, 52, 14, 140, FL_YELLOW);
        }
    }

    for (i = 0; i < 4; i++) {
        int32_t kv = knob_val_u8(last_trk, (uint8_t)(PL_K1 + i), c->k[i]);
        if (c->machine == MCH_SAMPLE && i == 0) {
            fmt_signed((kv - 50) * 12 / 50, "st", vt[i]);
            draw_dial(34 + i * 57, 184, 17, (float)kv * 0.01f, 1, MCH_K_LABELS[c->machine][i], vt[i],
                      knob_col_for(last_trk, (uint8_t)(PL_K1 + i)));
        } else {
            fmt_u_suf(kv, "%", vt[i]);
            draw_dial(34 + i * 57, 184, 17, (float)kv * 0.01f, 0, MCH_K_LABELS[c->machine][i], vt[i],
                      knob_col_for(last_trk, (uint8_t)(PL_K1 + i)));
        }
    }
}

static void draw_screen_env(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], v0[10], v1[10], v2[10], v3[10];
    int i;
    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, FLT_NAMES[c->flt_type]);
    str_append(title, " ");
    str_append(title, DRV_NAMES[c->drive_type]);
    draw_header(badge, title, env_page ? "2/2" : KMODE_NAMES[kmode], kmode == KMODE_MUTE ? FL_YELLOW : C_GRAY);

    /* Clean filter response + driven harmonic ghost */
    int32_t cut = knob_val_u8(last_trk, PL_CUTOFF, c->cutoff);
    int32_t res = knob_val_u8(last_trk, PL_RESO,   c->reso);
    int32_t drv = knob_val_u8(last_trk, PL_DRIVE,  c->drive);
    float cut01 = 0.08f + (float)cut * 0.0086f;
    float res01 = (float)res * 0.01f;
    cv_line(14, 140, 226, 140, C_LINE);
    {
        int32_t px = 14, py = 100, px2 = 14, py2 = 112;
        for (i = 0; i <= 52; i++) {
            float u = (float)i / 52.0f;
            int32_t sx = 14 + i * 4;
            float d = (u - cut01) * 4.5f;
            float resp;
            if (c->flt_type == FLT_HP) resp = u < cut01 ? 1.0f / (1.0f + d * d * 4.0f) : 1.0f;
            else if (c->flt_type == FLT_BP) resp = 1.0f / (1.0f + d * d * 5.0f);
            else resp = u > cut01 ? 1.0f / (1.0f + d * d * (c->flt_type == FLT_LP24 ? 6.0f : 3.0f)) : 1.0f;
            float peak = res01 * 1.15f / (1.0f + d * d * 18.0f);
            float mag = resp + peak;
            if (mag > 2.1f) mag = 2.1f;
            int32_t sy = 138 - (int32_t)(mag * 42.0f);
            int32_t sy2 = 138 - (int32_t)(mag * 32.0f) - (int32_t)((float)drv * 0.08f * fm_sinf(u * 20.0f));
            if (sy < 40) sy = 40;
            if (sy2 < 44) sy2 = 44;
            if (i > 0) {
                cv_line(px2, py2, sx, sy2, FL_ORANGE_DIM);
                cv_line(px, py, sx, sy, FL_ORANGE);
            }
            px = sx; py = sy; px2 = sx; py2 = sy2;
        }
        int32_t cx_dot = 14 + (int32_t)(cut01 * 208.0f);
        int32_t cy_dot = 138 - (int32_t)((1.0f + res01 * 1.0f) * 42.0f);
        if (cy_dot < 44) cy_dot = 44;
        cv_rect(cx_dot - 2, cy_dot - 2, 5, 5, FL_YELLOW);
    }

    if (env_page == 0u) {
        int32_t dec = knob_val_u8(last_trk, PL_DECAY, c->decay);
        fmt_u_suf(cut, "%", v0); fmt_u_suf(res, "%", v1); fmt_u_suf(dec, "%", v2); fmt_u_suf(drv, "%", v3);
        draw_dial(34,  184, 17, (float)cut * 0.01f, 0, "CUTOFF", v0, knob_col_for(last_trk, PL_CUTOFF));
        draw_dial(91,  184, 17, (float)res * 0.01f, 0, "RESO",   v1, knob_col_for(last_trk, PL_RESO));
        draw_dial(148, 184, 17, (float)dec * 0.01f, 0, "DECAY",  v2, knob_col_for(last_trk, PL_DECAY));
        draw_dial(205, 184, 17, (float)drv * 0.01f, 0, "DRIVE",  v3, knob_col_for(last_trk, PL_DRIVE));
    } else {
        int32_t tn = knob_val_s8(last_trk, PL_TUNE, c->tune);
        fmt_signed((int32_t)c->flt_env - 50, "", v0);
        fmt_u_suf(c->atk, "%", v1);
        if (c->choke == 0u) str_set(v2, "OFF");
        else { v2[0] = 'G'; v2[1] = (char)('0' + c->choke); v2[2] = 0; }
        fmt_signed(tn, "st", v3);
        draw_dial(34,  184, 17, (float)c->flt_env * 0.01f, 1, "FLT ENV", v0, FL_ORANGE);
        draw_dial(91,  184, 17, (float)c->atk     * 0.01f, 0, "ATTACK",  v1, FL_ORANGE);
        draw_dial(148, 184, 17, (float)c->choke   * 0.5f,  0, "CHOKE",   v2, FL_ORANGE);
        draw_dial(205, 184, 17, (float)(tn + 24) / 48.0f,  1, "TUNE",    v3, knob_col_for(last_trk, PL_TUNE));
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

    cv_line(16, 96, 224, 96, C_LINE);
    {
        int32_t px = 16, py = 96;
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
            int32_t sy = 96 - (int32_t)(w * 38.0f);
            if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
            px = sx; py = sy;
        }
    }
    int32_t rt = knob_val_u8(last_trk, PL_LFO_RATE,  c->lfo_rate);
    int32_t dp = knob_val_s8(last_trk, PL_LFO_DEPTH, c->lfo_depth);
    fmt_u_suf(rt, "%", v0);
    fmt_signed(dp, "%", v1);
    draw_dial(34,  184, 17, (float)rt * 0.01f, 0, "RATE",  v0, knob_col_for(last_trk, PL_LFO_RATE));
    draw_dial(91,  184, 17, (float)(dp + 100) * 0.005f, 1, "DEPTH", v1, knob_col_for(last_trk, PL_LFO_DEPTH));
    draw_dial(148, 184, 17, (float)c->lfo_dest / (float)(N_LDEST - 1), 0, "DEST", LDEST_NAMES[c->lfo_dest], FL_ORANGE);
    draw_dial(205, 184, 17, (float)c->lfo_mode / (float)(N_LMODE - 1), 0, "MODE", LMODE_NAMES[c->lfo_mode], FL_ORANGE);
}

static void draw_screen_seq(void)
{
    char badge[6], pg[8], v1[8], v2[8], v3[8];
    int s;
    if (sel_bus < N_TRACKS) { badge[0] = 'T'; badge[1] = (char)('1' + sel_bus); badge[2] = 0; }
    else if (sel_bus == BUS_FX1) str_set(badge, "FX1");
    else if (sel_bus == BUS_FX2) str_set(badge, "FX2");
    else str_set(badge, "MST");

    uint8_t len = active_lane_len(sel_bus);
    uint8_t npages = (uint8_t)(((len > 0u ? len : 1u) + 15u) >> 4);
    pg[0] = (char)('1' + step_page); pg[1] = '/'; pg[2] = (char)('0' + npages); pg[3] = 0;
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
    draw_dial(34,  184, 17, (float)cond / (float)(N_COND - 1), 0, "PROB",   COND_NAMES[cond], hc);
    draw_dial(91,  184, 17, (float)(mic + 7) / 14.0f,          1, "MICRO",  v1,               hc);
    draw_dial(148, 184, 17, (float)rtrg / 3.0f,                0, "RETRIG", v2,               hc);
    draw_dial(205, 184, 17, (float)st->vel / 127.0f,           0, "VEL",    v3,               hc);
}

static void draw_screen_fx(void)
{
    char v[4][10];
    int i;
    if (sel_bus == BUS_MASTER) {
        char sc_lbl[10];
        str_set(sc_lbl, "SC:");
        str_append(sc_lbl, SC_NAMES[pat.fx.mst_sc_src]);
        draw_header("MST", MDRV_NAMES[pat.fx.mst_drv_type], sc_lbl,
                    pat.fx.mst_sc_src != SC_OFF ? FL_YELLOW : C_GRAY);

        /* Left: 2x Tube/Tape Drive transfer curve */
        int32_t bcx = 62, bcy = 94;
        cv_line(16, bcy, 108, bcy, C_LINE);
        cv_line(bcx, 48, bcx, 140, C_LINE);
        float drv01 = (float)knob_val_u8(BUS_MASTER, PL_MST_DRIVE, pat.fx.mst_drive) * 0.01f;
        float gain = 1.0f + drv01 * drv01 * 4.5f;
        {
            int32_t px = 16, py = 136;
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
        int32_t rx0 = 124, ry0 = 48, rs = 86;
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
        outline(218, 48, 8, 86, C_DIM);
        {
            int32_t grh = (int32_t)(g_fviz.gr_norm * 82.0f);
            if (grh > 82) grh = 82;
            if (grh > 0) cv_rect(220, 50, 4, grh, FL_YELLOW);
        }

        int32_t dv = knob_val_u8(BUS_MASTER, PL_MST_DRIVE,  pat.fx.mst_drive);
        int32_t rl = knob_val_u8(BUS_MASTER, PL_MST_REL,    pat.fx.mst_rel);
        int32_t mx = knob_val_u8(BUS_MASTER, PL_MST_MIX,    pat.fx.mst_mix);
        fmt_u_suf(dv, "%", v[0]);
        fmt_signed(-(thr * 36 / 100), "dB", v[1]);
        fmt_u_suf(25 + rl * 4, "ms", v[2]);
        fmt_u_suf(mx, "%", v[3]);
        draw_dial(34,  184, 17, (float)dv  * 0.01f, 0, "DRIVE",  v[0], knob_col_for(BUS_MASTER, PL_MST_DRIVE));
        draw_dial(91,  184, 17, (float)thr * 0.01f, 0, "THRESH", v[1], knob_col_for(BUS_MASTER, PL_MST_THRESH));
        draw_dial(148, 184, 17, (float)rl  * 0.01f, 0, "REL",    v[2], knob_col_for(BUS_MASTER, PL_MST_REL));
        draw_dial(205, 184, 17, (float)mx  * 0.01f, 0, "MIX",    v[3], knob_col_for(BUS_MASTER, PL_MST_MIX));
        return;
    }

    if (sel_bus == BUS_FX2) {
        draw_header("FX2", FXB_NAMES[pat.fx.fx2_algo], pat.fx.fx2_muted ? "MUTED" : "REV",
                    pat.fx.fx2_muted ? FL_YELLOW : C_GRAY);
        /* Crescent REVERB: 3D inclined planetary rings + orbiting cloud grains around central source */
        static const float TILT_K[5] = { 0.08f, 0.85f, -0.92f, 0.52f, -0.68f };
        static const float SPD[5]    = { 0.85f, -0.65f, 0.50f, -0.38f, 0.28f };
        int32_t cx = 120, cy = 94;
        float dec  = (float)knob_val_u8(BUS_FX2, PL_FX2_K1, pat.fx.fx2_k[0]) * 0.01f;
        float damp = (float)knob_val_u8(BUS_FX2, PL_FX2_K2, pat.fx.fx2_k[1]) * 0.01f;
        float diff = (float)knob_val_u8(BUS_FX2, PL_FX2_K3, pat.fx.fx2_k[2]) * 0.01f;
        float t_s  = glo.visuals ? 0.0f : (float)(plat_ms() % 60000u) * 0.001f;
        int live   = g_fviz.fx2_env > 0.02f;
        int nr     = 2 + (int)(dec * 3.0f);
        float tilt_amp = 0.25f + diff * 0.95f;
        int r_idx, a;
        for (r_idx = 0; r_idx < nr; r_idx++) {
            float rad = (20.0f + (float)r_idx * 17.0f) * (0.72f + dec * 0.45f);
            float ci = fm_cosf(TILT_K[r_idx] * tilt_amp);
            float si = fm_sinf(TILT_K[r_idx] * tilt_amp);
            int32_t px = 0, py = 0;
            for (a = 0; a <= 24; a++) {
                float ang = (float)a * (FM_TWO_PI / 24.0f);
                float x0 = rad * fm_cosf(ang), z0 = rad * fm_sinf(ang);
                float y1 = -z0 * si, z1 = z0 * ci;
                int32_t sx = clamp(cx + (int32_t)x0, 14, 226);
                int32_t sy = clamp(cy + (int32_t)(y1 * 0.94f + z1 * 0.34f), 42, 146);
                if (a > 0) cv_line(px, py, sx, sy, z1 >= 0.0f ? (live ? FL_ORANGE : FL_ORANGE_DIM) : C_DIM);
                px = sx; py = sy;
            }
            int ns = 2 + (int)((1.0f - damp) * 3.0f);
            for (a = 0; a < ns; a++) {
                float pa = t_s * SPD[r_idx] + (float)a * (FM_TWO_PI / (float)ns) + (float)r_idx;
                float x0 = rad * fm_cosf(pa), z0 = rad * fm_sinf(pa);
                float y1 = -z0 * si, z1 = z0 * ci;
                int32_t sx = clamp(cx + (int32_t)x0, 14, 226);
                int32_t sy = clamp(cy + (int32_t)(y1 * 0.94f + z1 * 0.34f), 42, 146);
                cv_rect(sx - 1, sy - 1, 2, 2, (live && z1 >= 0.0f) ? FL_YELLOW : FL_ORANGE);
            }
        }
        cv_rect(cx - 3, cy - 3, 7, 7, live ? FL_YELLOW : FL_ORANGE);
        cv_rect(cx - 1, cy - 1, 3, 3, FL_WHITE);

        static const char *const RLBL[4] = { "DECAY", "DAMP", "DIFF", "TONE" };
        for (i = 0; i < 4; i++) {
            int32_t kv = knob_val_u8(BUS_FX2, (uint8_t)(PL_FX2_K1 + i), pat.fx.fx2_k[i]);
            fmt_u_suf(kv, "%", v[i]);
            draw_dial(34 + i * 57, 184, 17, (float)kv * 0.01f, 0, RLBL[i], v[i],
                      knob_col_for(BUS_FX2, (uint8_t)(PL_FX2_K1 + i)));
        }
        return;
    }

    /* BUS_FX1 (Send A) */
    const char *rtag = (pat.fx.fx1_algo == FXA_TAPE_DLY && fx1_page) ? "2/2" : (pat.fx.fx1_muted ? "MUTED" : "SEND A");
    draw_header("FX1", FXA_NAMES[pat.fx.fx1_algo], rtag, pat.fx.fx1_muted ? FL_YELLOW : C_GRAY);

    {
        float k0 = (float)knob_val_u8(BUS_FX1, PL_FX1_K1, pat.fx.fx1_k[0]) * 0.01f;
        float k1 = (float)knob_val_u8(BUS_FX1, PL_FX1_K2, pat.fx.fx1_k[1]) * 0.01f;
        float k2 = (float)knob_val_u8(BUS_FX1, PL_FX1_K3, pat.fx.fx1_k[2]) * 0.01f;
        float k3 = (float)knob_val_u8(BUS_FX1, PL_FX1_K4, pat.fx.fx1_k[3]) * 0.01f;
        int live = g_fviz.fx1_env > 0.02f;
        float t_s = glo.visuals ? 0.0f : (float)(plat_ms() % 60000u) * 0.001f;

        if (pat.fx.fx1_algo == FXA_TAPE_DLY) {
            /* Crescent TAPE DELAY: twin rotating 3-spoke reels + tape pack + sliding Write/Read heads */
            int32_t lx = 68, rx = 172, cy = 88, R = 24, r_hub = 6;
            int32_t pack_r = r_hub + 5 + (int32_t)(k1 * 9.0f);
            int32_t head_y = 132;
            int32_t half_sep = 10 + (int32_t)(fm_sqrtf(k0) * 28.0f);
            int32_t wx = 120 - half_sep, rxh = 120 + half_sep;
            float ang = -t_s * (1.2f + (1.0f - k0) * 2.5f);
            int s_idx, a;
            uint16_t reel_c = live ? FL_ORANGE : FL_ORANGE_DIM;
            uint16_t loop_c = (k1 > 0.85f && live) ? FL_YELLOW : (live ? FL_ORANGE : C_GRAY);

            for (s_idx = 0; s_idx < 2; s_idx++) {
                int32_t rcx = s_idx ? rx : lx;
                for (a = 0; a < 24; a++) {
                    float a0 = (float)a * (FM_TWO_PI / 24.0f);
                    float a1 = (float)(a + 1) * (FM_TWO_PI / 24.0f);
                    cv_line(rcx + (int32_t)(fm_cosf(a0) * R), cy + (int32_t)(fm_sinf(a0) * R),
                            rcx + (int32_t)(fm_cosf(a1) * R), cy + (int32_t)(fm_sinf(a1) * R), reel_c);
                    if ((a & 1) == 0)
                        cv_pset(rcx + (int32_t)(fm_cosf(a0) * pack_r), cy + (int32_t)(fm_sinf(a0) * pack_r), loop_c);
                    if ((a & 3) == 0)
                        cv_pset(rcx + (int32_t)(fm_cosf(a0) * r_hub), cy + (int32_t)(fm_sinf(a0) * r_hub), FL_WHITE);
                }
                for (a = 0; a < 3; a++) {
                    float sa = ang + (s_idx ? 0.55f : 0.0f) + (float)a * (FM_TWO_PI / 3.0f);
                    cv_line(rcx + (int32_t)(fm_cosf(sa) * (r_hub + 1)), cy + (int32_t)(fm_sinf(sa) * (r_hub + 1)),
                            rcx + (int32_t)(fm_cosf(sa) * (R - 4)), cy + (int32_t)(fm_sinf(sa) * (R - 4)),
                            live ? FL_WHITE : C_GRAY);
                }
            }
            cv_line(lx, cy - R, rx, cy - R, loop_c);
            cv_line(lx - 4, head_y, rx + 4, head_y, live ? FL_ORANGE : FL_ORANGE_DIM);
            cv_line(lx - R, cy + 8, lx - 4, head_y, FL_ORANGE_DIM);
            cv_line(rx + R, cy + 8, rx + 4, head_y, FL_ORANGE_DIM);
            cv_rect(wx - 4,  head_y - 5, 9, 10, FL_ORANGE);
            cv_rect(rxh - 4, head_y - 5, 9, 10, live ? FL_YELLOW : FL_WHITE);
        } else if (pat.fx.fx1_algo == FXA_PING_PONG) {
            /* Crescent PING PONG: stereo alternating echo bars around center dry line */
            int32_t cy = 94, hmax = 44;
            int32_t gap = 9 + (int32_t)(k0 * 18.0f);
            float fb = 0.20f + k1 * 0.72f;
            float a = 1.0f;
            int now = live ? ((int)(t_s * (2.5f + (1.0f - k0) * 4.5f)) % 8) : -1;
            int k;
            cv_line(120, cy - hmax, 120, cy + hmax, C_LINE);
            for (k = 1; k <= 8; k++) {
                int side = (k & 1) ? -1 : 1;
                int32_t x = 120 + side * (gap * ((k + 1) / 2) + 4);
                if (k > 1) a *= fb;
                int32_t h = (int32_t)(a * (float)hmax);
                if (x < 16 || x > 224 || h < 2) break;
                uint16_t col = ((k - 1) == now) ? FL_YELLOW : (k < 4 ? FL_ORANGE : FL_ORANGE_DIM);
                cv_rect(x - 2, cy - h, 4, h * 2 + 1, col);
            }
        } else if (pat.fx.fx1_algo == FXA_BEADY || pat.fx.fx1_algo == FXA_CLOUDY) {
            /* Crescent BEADY / CLOUDY: granular buffer bar + floating stereo grain capsules */
            int g;
            cv_line(16, 94, 224, 94, C_LINE);
            int ng = 6 + (int)(k2 * 10.0f);
            for (g = 0; g < ng; g++) {
                uint32_t h = (uint32_t)(g * 2654435761u) ^ 0xC10D5001u;
                float u = (float)(h & 0xFFu) * (1.0f / 256.0f);
                float vpos = (float)((h >> 8) & 0xFFu) * (1.0f / 256.0f) - 0.5f;
                float drift = fm_sinf(t_s * (0.9f + u) + (float)g) * 10.0f;
                int32_t gx = clamp(24 + (int32_t)(u * 184.0f + drift), 16, 214);
                int32_t gy = clamp(94 + (int32_t)(vpos * (30.0f + k3 * 52.0f)), 46, 140);
                int32_t gw = 6 + (int32_t)(k1 * 22.0f);
                int32_t gh = 4 + (int32_t)((1.0f - u) * 5.0f);
                uint16_t col = (live && (g % 3 == 0)) ? FL_YELLOW : ((g & 1) ? FL_ORANGE : FL_ORANGE_DIM);
                outline(gx, gy - gh / 2, gw, gh, col);
            }
            int32_t head_x = 18 + (int32_t)(k0 * 204.0f);
            cv_line(head_x, 48, head_x, 140, FL_WHITE);
        } else if (pat.fx.fx1_algo == FXA_TRYAD) {
            draw_viz_coupled(1, k0, k1, k2, k3, g_fviz.fx1_env, t_s);
        } else {
            /* Crescent SAP: pure wireframe organic filament arcs */
            int f;
            for (f = 0; f < 4; f++) {
                int32_t px = 22, py = 94;
                uint16_t col = (f == 0 && live) ? FL_YELLOW : (f < 2 ? FL_ORANGE : FL_ORANGE_DIM);
                for (i = 0; i <= 36; i++) {
                    float u = (float)i * (1.0f / 36.0f);
                    int32_t sx = 22 + (i * 196) / 36;
                    float wave = fm_sinf(u * FM_PI) *
                                 fm_sinf(u * (5.0f + k0 * 10.0f + (float)f * 2.0f) + t_s * (1.5f + k1 * 3.0f));
                    int32_t sy = clamp(94 + (int32_t)(wave * (16.0f + k2 * 26.0f) + ((float)f - 1.5f) * 8.0f), 44, 144);
                    if (i > 0) cv_line(px, py, sx, sy, col);
                    px = sx; py = sy;
                }
            }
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
        draw_dial(34 + i * 57, 184, 17, (float)kv * 0.01f, 0, lbls[i], v[i],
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
        /* locate preceding white key index */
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
    draw_header("MEM", ACTS[save_act], "SEL=OK", FL_YELLOW);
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
    cv_text(14, 194, &FONT_XS, "ALGO: ACTION   SELECT: SLOT", C_GRAY);
    cv_text(14, 212, &FONT_XS, "HOLD SAVE: QUICK SAVE", C_GRAY);
}

static void draw_screen_glo(void)
{
    int i;
    char val[16];
    for (i = 0; i < N_GLO; i++) {
        int32_t y = 4 + i * 16;
        int on = (i == (int)glo_sel);
        if (on) outline(6, y - 1, 228, 16, FL_ORANGE);
        cv_text(12, y, &FONT_S, GLO_NAMES[i], on ? FL_ORANGE : FL_ORANGE_DIM);
        val[0] = 0;
        switch (i) {
        case GLO_BRIGHT:   fmt_u_suf(glo.bright, "%", val); break;
        case GLO_CLOCK:    str_set(val, glo.clock_src == 0 ? "INT" : (glo.clock_src == 1 ? "MIDI" : "TRS")); break;
        case GLO_LARGE_UI: str_set(val, glo.large_ui ? "ON" : "OFF"); break;
        case GLO_MIDI_CH:  if (glo.midi_ch == 0) str_set(val, "OMNI"); else fmt_u_suf(glo.midi_ch, "", val); break;
        case GLO_PANIC:    str_set(val, "TURN"); break;
        case GLO_PERF:     break;
        case GLO_SWING:    fmt_u_suf(glo.swing, "%", val); break;
        case GLO_TEMPO:    fmt_u_suf(glo.tempo_bpm, " BPM", val); break;
        case GLO_VISUALS:  str_set(val, glo.visuals ? "STILL" : "LIVE"); break;
        default: break;
        }
        if (val[0]) cv_text(228 - text_w(&FONT_S, val), y, &FONT_S, val, on ? FL_WHITE : C_GRAY);
    }

    /* Crescent-style bottom PERF strip under the GLO list */
    cv_line(8, 162, 232, 162, C_LINE);
    {
        char c1[8], c2[8], pk[8], lt[8], ar[12], bld[10];
        fmt_u_suf((int32_t)(prof_voice_q8 >> 8), "%", c1);
        fmt_u_suf((int32_t)(prof_fx_q8 >> 8), "%", c2);
        fmt_u_suf((int32_t)prof_peak_pct, "%", pk);
        itoa_dec((int32_t)prof_late, lt);
        itoa_dec(g_vviz.arena_used_kb, ar);
        str_append(ar, "/");
        { char tb[6]; itoa_dec(g_vviz.arena_total_kb, tb); str_append(ar, tb); str_append(ar, "K"); }
        fmt_hex8(FM1B_BUILD, bld);

        cv_text(10,  168, &FONT_T, "CORE1", C_GRAY); cv_text(10,  181, &FONT_XS, c1, FL_ORANGE);
        cv_text(62,  168, &FONT_T, "CORE2", C_GRAY); cv_text(62,  181, &FONT_XS, c2, FL_ORANGE);
        cv_text(114, 168, &FONT_T, "PEAK",  C_GRAY); cv_text(114, 181, &FONT_XS, pk, FL_YELLOW);
        cv_text(166, 168, &FONT_T, "LATE",  C_GRAY); cv_text(166, 181, &FONT_XS, lt, prof_late ? FL_RED : C_GRAY);

        cv_text(10,  202, &FONT_T, "ARENA", C_GRAY); cv_text(10,  215, &FONT_XS, ar, FL_WHITE);
        cv_text(86,  202, &FONT_T, "SMPL",  C_GRAY);
        { char sb[8]; itoa_dec((int32_t)g_sbank.count, sb); cv_text(86, 215, &FONT_XS, sb, FL_WHITE); }
        cv_text(142, 202, &FONT_T, "DEV",   C_GRAY); cv_text(142, 215, &FONT_XS, bld, FL_WHITE);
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
    case HL_FLT:
        draw_list_rows(tb, "FILTER", FLT_NAMES, N_FLT, (int)c->flt_type);
        break;
    case HL_DRV:
        draw_list_rows(tb, "DRIVE", DRV_NAMES, N_DRV, (int)c->drive_type);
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
    if (fl_str_eq(what, "fx1_algo"))   { *got = (int)pat.fx.fx1_algo; return 1; }
    if (fl_str_eq(what, "sc_src"))     { *got = (int)pat.fx.mst_sc_src; return 1; }
    if (fl_str_eq(what, "step0_on"))   { *got = (pat.steps[sel_bus][0].flags & SF_TRIG) != 0; return 1; }
    if (fl_str_eq(what, "step0_plock")){ *got = plock_step_has(&pat, sel_bus, 0); return 1; }
    if (fl_str_eq(what, "hot_list"))   { *got = (int)hot_list; return 1; }
    if (fl_str_eq(what, "nan_cnt"))    { *got = (int)dbg_nan_cnt; return 1; }
    if (fl_str_eq(what, "max_steps_blk")) { *got = (int)dbg_max_steps_blk; return 1; }
    if (fl_str_eq(what, "menus_alpha")) {
        *got = list_is_alpha(MCH_NAMES, 0, N_MCH)
            && list_is_alpha(FLT_NAMES, 0, N_FLT)
            && list_is_alpha(DRV_NAMES, 0, N_DRV)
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
