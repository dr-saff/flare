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
#include "filter_multi.h"
#include "plaits_voice.h"

#ifndef FM1B_BUILD
#define FM1B_BUILD 0u
#endif

/* Shared store / backup scratch buffer (app.h APP_STORE_BUF / APP_BACKUP_BUF) */
uint8_t flare_store_buf[4096];

/* Smooth anti-pop fade-out / mute hold / fade-in around rare fallback NOR 4 KiB sector erases.
 * Normal live saves append to pre-erased log sectors via flash_write_paced() with ZERO erases and ZERO mute! */
static volatile uint8_t  seq_running;
static volatile uint8_t  flash_mute_req;
static volatile uint8_t  flash_audio_live;
static volatile uint32_t audio_block_seq;
static uint8_t           flash_mute_depth;
static float             flash_mute_gain = 1.0f;
static uint32_t          dbg_live_erases = 0u;
static uint32_t          dbg_live_mutes  = 0u;

static void flash_mute_begin(void)
{
    if (seq_running) dbg_live_mutes++;
    if (flash_mute_depth++ == 0u) {
        flash_mute_req = 1u;
#if !defined(PLAT_HOST) && !defined(PLAT_WEB)
        if (flash_audio_live) {
            uint32_t t0 = plat_ms();
            while (plat_ms() - t0 < 24u) { }
        }
#endif
    }
}

static void flash_mute_end(void)
{
    if (flash_mute_depth > 0u && --flash_mute_depth == 0u) {
        flash_mute_req = 0u;
    }
}

static int flash_erase_tracked(uint32_t off)
{
    if (seq_running) dbg_live_erases++;
    return plat_data_erase(off);
}

/* Pace 256-byte NOR page programs onto the post-render idle window of each 5.8 ms audio block
 * when audio is unmuted, so log-structured saves complete with ZERO dropout, click, or interruption. */
static int flash_write_paced(uint32_t off, const void *src, uint32_t n)
{
    const uint8_t *p = (const uint8_t *)src;
    while (n) {
        uint32_t chunk = 256u - (off & 0xFFu);
        if (chunk > n) chunk = n;
#if !defined(PLAT_HOST) && !defined(PLAT_WEB)
        if (flash_audio_live && !flash_mute_req) {
            uint32_t s = audio_block_seq, t0 = plat_ms();
            while (audio_block_seq == s && (plat_ms() - t0) < 12u) { }
        }
#endif
        if (plat_data_write(off, p, chunk) != 0) return -1;
        off += chunk;
        p += chunk;
        n -= chunk;
    }
    return 0;
}

#include "pat_bank.h"

/* Physical FM-1 key maps (0=F3 .. 26=G5):
 *   11 black keys = silent track/bus select (T1..T8, FX1, FX2, MST)
 *   16 white keys = 16 steps when REC is ON; when REC is OFF, aligned white keys below/left of
 *                   each black key (T1..T8 = F3,G3,A3,C4,D4,F4,G4,A4; FX1/FX2/MST = C5,D5,F5) play/mute,
 *                   and last white key G5 (key 26, W15) toggles PLAY (LED ON) <-> MUTE (LED OFF). */
static const uint8_t WHITE_KEYS[16]       = PLAT_WHITE_KEYS;
static const uint8_t BLACK_KEYS[11]       = PLAT_BLACK_KEYS;
static const uint8_t TRACK_WHITE_KEYS[11] = { 0, 2, 4, 7, 9, 12, 14, 16, 19, 21, 24 };
#define MUTE_TOGGLE_KEY 26u /* last white key G5 (W15): LED ON = white keys PLAY, LED OFF = white keys MUTE */

/* Active state */
static pattern_t pat;
static glo_cfg_t glo;
static uint8_t   glo_dirty       = 0u;
static uint32_t  glo_dirty_at    = 0u;
static uint8_t   active_pat_slot = 1u; /* 0 = INIT/unsaved, 1..16 = active pattern bank slot */

static inline void mark_glo_dirty(void)
{
    glo_dirty = 1u;
    glo_dirty_at = plat_ms();
}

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
    SCR_TRIG,
    SCR_SAVE,
    SCR_GLO,
    N_SCR
};

static uint8_t  screen       = SCR_HOME;
static uint8_t  home_prev_screen = SCR_HOME;
static uint8_t  sel_bus      = 0u;        /* 0..7 = T1..T8, 8 = FX1, 9 = FX2, 10 = MASTER */
static uint8_t  last_trk     = 0u;        /* 0..7 last voice track */
static uint8_t  step_rec     = 0u;        /* 1 = Elektron Grid Step Sequencer on 16 white keys (REC tap) */
static uint8_t  white_mute   = 0u;        /* 0 = white keys PLAY (G5 LED ON), 1 = white keys MUTE (G5 LED OFF) */
static uint8_t  kb_mode      = 0u;        /* 1 = 27-key chromatic keyboard mode (ARP + PLAY chord) */
static int8_t   kb_oct       = 0;         /* -2..+3 octave shift in kb_mode */
static uint8_t  step_page    = 0u;        /* 0..7 (pages 1..8 -> up to 128 steps) */
static uint8_t  tfx_page     = 0u;        /* 0 = BARK main, 1 = BARK Page 2 Ring Mod */
static uint8_t  fx1_page     = 0u;        /* 0 = Main FX1, 1 = Tape Delay Page 2 (Speed/Width/Freeze/Wow) */
static uint8_t  lfo_st_cur_trk[N_TRACKS]; /* LFO STEPS selected step cursor per track */
static uint8_t  glo_sel      = 0u;        /* GLO menu row */
/* Crescent-exact SAVE (PATTERNS) screen state */
#define SAVE_HOLD_MS      450u
#define SAVE_CONFIRM_MS   3000u
#define REC_FILL_HOLD_MS  350u
static uint8_t  preset_cursor   = 1u;     /* 0 = 00 INIT PATCH, 1..16 = user slots 0..15 */
static uint8_t  preset_confirm  = 0u;     /* 0 = none, 1 = overwrite armed, 2 = clear armed */
static uint32_t preset_confirm_at = 0u;
static uint8_t  preset_renaming = 0u;
static uint8_t  preset_ren_pos  = 0u;     /* 0..PAT_NAME_MAX-1 */
static char     preset_ren_buf[16];
static uint8_t  pat_revert_buf[PAT_SLOT_MAX];
static uint32_t pat_revert_len  = 0u;
static uint8_t  pat_revert_valid = 0u;
static uint8_t  pat_revert_slot = 0u;
static int8_t   held_step    = -1;        /* 0..127 white key currently held for Elektron P-Lock */
static uint8_t  held_step_plocked = 0u;   /* 1 if a knob was turned while holding white key */
static uint8_t  live_rec     = 0u;
static uint32_t rec_hold_t0  = 0u;
static uint8_t  rec_combo    = 0u;
static uint8_t  arp_combo    = 0u;
static uint8_t  dirty        = 0u;
static uint32_t save_hold_t0 = 0u;
static uint8_t  save_long_fired = 0u;
static uint32_t toast_until  = 0u;
static char     toast_msg[24];
static uint32_t boot_splash_until = 1u; /* nonzero until boot splash finishes; set in app_init */
#define BOOT_SPLASH_MS             1400u /* normal power-on splash */
#define BOOT_SPLASH_OTA_MS         7000u /* post-OTA hold: covers Stage 1 -> Stage 2 / resources handoff without flashing HOME */
#define BOOT_SPLASH_OTA_DISMISS_MS 2500u /* earliest time a key/button press can dismiss the post-OTA splash */

/* Crescent-style fullscreen scrollable hot-list popup when turning discrete-list encoders */
enum {
    HL_NONE = 0,
    HL_MCH,
    HL_LXR_SUB,
    HL_PLAITY_SUB,
    HL_SAMPLE,
    HL_RINGY_SUB,
    HL_BODY_SUB,
    HL_EMODE,
    HL_FLT,
    HL_BARK,
    HL_LFO_WAVE,
    HL_LFO_DEST,
    HL_SEQ_MODE,
    HL_FX1,
    HL_FX1_SUB,
    HL_FX2,
    HL_SC,
    HL_MDRV
};
#define HOT_LIST_MS      950u
#define HOT_LIST_LUI_MS  1600u
#define LUI_POPUP_MS     950u
#define LUI_KSKA_HOLD_MS 2400u
#define LUI_LIST_VIS     5
#define LUI_LIST_ROW_H   40
static uint8_t  hot_list       = HL_NONE;
static uint32_t hot_list_until = 0u;
static uint32_t ui_turned_at[NE];
static uint8_t  last_lxr_mch[N_TRACKS];
static uint8_t  last_plaits_mch[N_TRACKS];

static inline void ui_clear_turned(void)
{
    memset(ui_turned_at, 0, sizeof(ui_turned_at));
}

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
static volatile uint8_t seq_fire_now = 0u; /* fire step 0 ONCE on first block after PLAY! */
static float    seq_phase    = 0.0f;
static uint32_t seq_tick_cnt = 0u;        /* master 16th step counter */
static uint8_t  trk_step[N_BUS];          /* current step 0..127 per lane */
static uint32_t trk_bar_cnt[N_BUS];       /* loop iteration count for X:Y conditions (Y=2..8) */
static uint32_t seq_rng      = 0xF1A2E001u;
typedef struct {
    uint8_t  late_active;
    uint8_t  late_step;
    uint32_t late_bar;
    float    late_rem;       /* samples until late microtimed step fires */
    float    late_intv;      /* track step interval saved for retrig spacing */
    uint8_t  early_active;
    uint8_t  early_step;
    uint32_t early_bar;
    float    early_rem;      /* samples until early look-ahead step fires */
    float    early_intv;     /* track step interval saved for retrig spacing */
    uint8_t  early_done;     /* 1 = next grid step already scheduled early */
    uint8_t  retrig_left;    /* remaining extra ratchet hits (0..3) */
    uint8_t  retrig_step;
    float    retrig_note;
    float    retrig_vel;
    float    retrig_intv;    /* samples between retrig hits */
    float    retrig_rem;     /* samples until next retrig hit */
} trk_sched_t;
static trk_sched_t trk_sched[N_TRACKS];
static uint32_t dbg_micro_late_cnt  = 0u;
static uint32_t dbg_micro_early_cnt = 0u;
static uint32_t dbg_retrig_cnt      = 0u;
static uint32_t dbg_glo_saves_play  = 0u;
static uint32_t prev_keys    = 0u;
static uint32_t prev_btns    = 0u;

/* Lock-free UI -> Audio ISR event queue (so UI NEVER mutates voice/arena/FX state directly!) */
enum {
    UIEV_TRIG = 1,
    UIEV_NOTE_OFF,
    UIEV_SYNC_KIT,
    UIEV_PANIC,
    UIEV_LOAD_FLASH,
    UIEV_PLAY_START,
    UIEV_PLAY_STOP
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
static volatile uint32_t prof_voice_q8 = 0u, prof_fx_q8 = 0u, prof_fx_only_q8 = 28u << 8;
static volatile uint32_t prof_c1_peak_pct = 0u, prof_c2_peak_pct = 0u, prof_late = 0u;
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

static void str_copy(char *dst, const char *src, int n)
{
    int i = 0;
    if (src) {
        for (; src[i] && i < n - 1; i++) dst[i] = src[i];
    }
    dst[i] = 0;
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

static void fmt_midi_note(int32_t note, char *out)
{
    static const char *const NNAME[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    str_set(out, NNAME[note % 12]);
    itoa_dec((note / 12) - 1, out + (out[1] ? 2 : 1));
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
#define STATE_MAGIC 0x38544C46u /* "FLT8" */
#define GLO_MAGIC   0x33474C46u /* "FLG3" */

typedef struct {
    uint32_t magic;
    uint8_t  pat_slot;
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

/* 4-sector log-structured Working State + Global Config in PLAT_XDATA0 (0x93000..0x96FFF):
 * 1 active sector + 3 pre-erased spares => Quick-Save, Pattern Store, and GLO saves write via
 * flash_write_paced() with ZERO sector erases and ZERO audio mute/interruption! */
#define WORK_LOG_BASE  PLAT_XDATA0_LO /* 0x93000u */
#define WORK_LOG_NSEC  4u
#define WORK_LOG_MAX   4096u
#define WORK_LOG_MAGIC 0x33574C46u    /* "FLW3" */

typedef struct {
    uint32_t  magic;
    uint32_t  crc32;      /* CRC32 of [8 .. total_len) */
    uint32_t  seq;        /* monotonic sequence number */
    uint16_t  total_len;  /* sizeof(work_log_hdr_t) + state payload */
    uint16_t  rsv;
    glo_cfg_t glo;
} work_log_hdr_t;

static uint8_t  work_log_cur_sec = 0xFFu;
static uint32_t work_log_seq     = 0u;
static uint8_t  work_log_inited  = 0u;

static inline uint32_t work_log_addr(uint8_t sec)
{
    return WORK_LOG_BASE + (uint32_t)sec * 0x1000u;
}

static uint32_t pack_state_payload(uint8_t *dst, uint32_t max_len)
{
    state_hdr_t *h = (state_hdr_t *)(void *)dst;
    uint32_t off = (uint32_t)sizeof(state_hdr_t);
    uint16_t ns = 0u, nl = 0u;
    int l, s;
    uint32_t i;
    if (max_len < off) return 0u;
    h->magic = STATE_MAGIC;
    h->pat_slot = active_pat_slot;
    memcpy(h->name, pat.name, sizeof(h->name));
    memcpy(h->trk, pat.trk, sizeof(h->trk));
    h->fx = pat.fx;
    memcpy(h->bus_len, pat.bus_len, sizeof(h->bus_len));
    for (l = 0; l < N_BUS; l++) {
        for (s = 0; s < (int)MAX_STEPS; s++) {
            const step_t *st = &pat.steps[l][s];
            if (st->flags || st->note != 0 || st->cond_micro != ((7u << 4) | COND_100)) {
                if (off + sizeof(packed_step_t) <= max_len - 16u) {
                    packed_step_t ps;
                    ps.lane_step = pl_make_key((uint8_t)l, (uint8_t)s);
                    ps.st = *st;
                    memcpy(dst + off, &ps, sizeof(ps));
                    off += (uint32_t)sizeof(ps);
                    ns++;
                }
            }
        }
    }
    for (i = 0; i < MAX_PLOCKS; i++) {
        if (pat.locks[i].key != PL_EMPTY) {
            if (off + sizeof(plock_t) <= max_len) {
                memcpy(dst + off, &pat.locks[i], sizeof(plock_t));
                off += (uint32_t)sizeof(plock_t);
                nl++;
            }
        }
    }
    h->n_steps_packed = ns;
    h->n_locks_packed = nl;
    return off;
}

static int unpack_state_payload(const uint8_t *src, uint32_t n)
{
    if (n < (uint32_t)sizeof(state_hdr_t)) return -1;
    const state_hdr_t *h = (const state_hdr_t *)(const void *)src;
    if (h->magic != STATE_MAGIC) return -1;
    uint32_t off = (uint32_t)sizeof(state_hdr_t);
    uint32_t i;
    flare_load_init(&pat);
    active_pat_slot = h->pat_slot <= PAT_BANK_COUNT ? h->pat_slot : 1u;
    preset_cursor = active_pat_slot;
    memcpy(pat.name, h->name, sizeof(pat.name));
    pat.name[PAT_NAME_MAX] = 0;
    memcpy(pat.trk, h->trk, sizeof(pat.trk));
    pat.fx = h->fx;
    memcpy(pat.bus_len, h->bus_len, sizeof(pat.bus_len));
    for (i = 0; i < h->n_steps_packed && off + sizeof(packed_step_t) <= n; i++) {
        packed_step_t ps;
        memcpy(&ps, src + off, sizeof(ps));
        off += (uint32_t)sizeof(ps);
        uint8_t lane = (uint8_t)(ps.lane_step >> 7);
        uint8_t step = (uint8_t)(ps.lane_step & 127u);
        if (lane < N_BUS) pat.steps[lane][step] = ps.st;
    }
    for (i = 0; i < h->n_locks_packed && off + sizeof(plock_t) <= n && i < MAX_PLOCKS; i++) {
        memcpy(&pat.locks[i], src + off, sizeof(plock_t));
        off += (uint32_t)sizeof(plock_t);
    }
    plock_rebuild_index(&pat);
    dirty = 0u;
    return 0;
}

static void work_log_scan(void)
{
    uint8_t s;
    work_log_cur_sec = 0xFFu;
    work_log_seq = 0u;
    for (s = 0; s < WORK_LOG_NSEC; s++) {
        const uint8_t *raw = plat_data(work_log_addr(s));
        if (!raw) continue;
        work_log_hdr_t wh;
        memcpy(&wh, raw, sizeof(wh));
        if (wh.magic == WORK_LOG_MAGIC &&
            wh.total_len >= (uint16_t)(sizeof(work_log_hdr_t) + sizeof(state_hdr_t)) &&
            wh.total_len <= WORK_LOG_MAX &&
            pat_crc32(raw + 8u, (uint32_t)wh.total_len - 8u) == wh.crc32) {
            if (wh.seq > work_log_seq) {
                work_log_seq = wh.seq;
                work_log_cur_sec = s;
            }
        }
    }
    work_log_inited = 1u;
}

/* Reclaim ONE superseded sector in PLAT_XDATA0 (returns 1 if erased, 0 if all spares clean). */
static int work_log_gc_step(int live_audio)
{
    uint8_t s;
    if (!work_log_inited) work_log_scan();
    for (s = 0; s < WORK_LOG_NSEC; s++) {
        if (s == work_log_cur_sec) continue;
        uint32_t addr = work_log_addr(s);
        if (!pat_slot_is_erased(addr, WORK_LOG_MAX)) {
            if (live_audio) flash_mute_begin();
            int rc = flash_erase_tracked(addr);
            if (live_audio) flash_mute_end();
            return rc == 0 ? 1 : -1;
        }
    }
    return 0;
}

static void work_log_gc_all_boot(void)
{
    uint8_t k;
    for (k = 0; k < WORK_LOG_NSEC; k++) {
        if (work_log_gc_step(0) <= 0) break;
    }
}

static void work_log_clear_all(void)
{
    uint8_t s;
    for (s = 0; s < WORK_LOG_NSEC; s++) {
        uint32_t addr = work_log_addr(s);
        if (!pat_slot_is_erased(addr, WORK_LOG_MAX)) {
            (void)plat_data_erase(addr);
        }
    }
    work_log_cur_sec = 0xFFu;
    work_log_seq = 0u;
    work_log_inited = 1u;
}

static int save_working_to_flash(int silent)
{
    if (backup_hold) return -1;
    if (!work_log_inited) work_log_scan();

    uint32_t pay_max = WORK_LOG_MAX - (uint32_t)sizeof(work_log_hdr_t);
    if (pay_max > APP_STORE_PAYLOAD_MAX) pay_max = APP_STORE_PAYLOAD_MAX;
    uint32_t pay_len = pack_state_payload(flare_store_buf + sizeof(work_log_hdr_t), pay_max);
    if (pay_len == 0u) {
        if (!silent) show_toast("SAVE ERR");
        return -1;
    }
    uint32_t total = (uint32_t)sizeof(work_log_hdr_t) + pay_len;
    work_log_hdr_t *wh = (work_log_hdr_t *)(void *)flare_store_buf;
    memset(wh, 0, sizeof(*wh));
    wh->magic = WORK_LOG_MAGIC;
    wh->seq = work_log_seq + 1u;
    wh->total_len = (uint16_t)total;
    wh->glo = glo;
    wh->crc32 = pat_crc32(flare_store_buf + 8u, total - 8u);

    uint8_t start = (work_log_cur_sec < WORK_LOG_NSEC) ? (uint8_t)((work_log_cur_sec + 1u) % WORK_LOG_NSEC) : 0u;
    uint8_t target = 0xFFu, k;
    for (k = 0; k < WORK_LOG_NSEC; k++) {
        uint8_t s = (uint8_t)((start + k) % WORK_LOG_NSEC);
        if (pat_slot_is_erased(work_log_addr(s), WORK_LOG_MAX)) {
            target = s;
            break;
        }
    }
    if (target == 0xFFu) {
        /* Fallback only if 4+ saves happened with zero idle pause: erase 1 superseded sector */
        if (work_log_gc_step(1) > 0) {
            for (k = 0; k < WORK_LOG_NSEC; k++) {
                uint8_t s = (uint8_t)((start + k) % WORK_LOG_NSEC);
                if (pat_slot_is_erased(work_log_addr(s), WORK_LOG_MAX)) {
                    target = s;
                    break;
                }
            }
        }
    }
    if (target == 0xFFu || pat_write_sector_paced(work_log_addr(target), flare_store_buf, total) != 0) {
        if (!silent) show_toast("SAVE ERR");
        return -1;
    }
    work_log_cur_sec = target;
    work_log_seq = wh->seq;
    dirty = 0u;
    glo_dirty = 0u;
    if (!silent) show_toast("SAVED");
    return 0;
}

static void save_glo_to_flash(void)
{
    if (seq_running) dbg_glo_saves_play++;
    (void)save_working_to_flash(1);
}

static void sanitize_glo(void)
{
    if (glo.tempo_bpm < 20u || glo.tempo_bpm > 300u) glo.tempo_bpm = 124u;
    if (glo.swing < 50u || glo.swing > 75u) glo.swing = 50u;
    if (glo.def_slot > PAT_BANK_COUNT) glo.def_slot = 0u;
    if (glo.scale >= N_SCALE) glo.scale = SCALE_12TET;
    if (glo.scale_root >= 12u) glo.scale_root = 0u;
}

static void load_from_flash(void)
{
    work_log_scan();
    if (work_log_cur_sec < WORK_LOG_NSEC) {
        const uint8_t *raw = plat_data(work_log_addr(work_log_cur_sec));
        if (raw) {
            work_log_hdr_t wh;
            memcpy(&wh, raw, sizeof(wh));
            if (wh.magic == WORK_LOG_MAGIC && wh.total_len <= WORK_LOG_MAX &&
                unpack_state_payload(raw + sizeof(work_log_hdr_t),
                                     (uint32_t)wh.total_len - (uint32_t)sizeof(work_log_hdr_t)) == 0) {
                glo = wh.glo;
                sanitize_glo();
                voice_set_scale(glo.scale, glo.scale_root);
                glo_dirty = 0u;
                return;
            }
        }
    }
    /* Fallback: legacy OBJ_STATE + OBJ_GLO (e.g. first upgrade or after USB Backup Restore) */
    int n = plat_store_load(OBJ_STATE, flare_store_buf, APP_STORE_PAYLOAD_MAX);
    if (n >= (int)sizeof(state_hdr_t)) {
        (void)unpack_state_payload(flare_store_buf, (uint32_t)n);
    }
    {
        glo_save_t gs;
        memset(&gs, 0, sizeof(gs));
        int gn = plat_store_load(OBJ_GLO, &gs, (uint32_t)sizeof(gs));
        if (gn >= 12 && gs.magic == GLO_MAGIC) {
            glo = gs.glo;
            sanitize_glo();
        }
    }
    voice_set_scale(glo.scale, glo.scale_root);
    glo_dirty = 0u;
}

/* Backup hooks (USB Backup runs with audio stopped/held; flush OBJ_STATE + OBJ_GLO for backup archive) */
int  app_backup_playing(void) { return (int)seq_running; }
void app_backup_flush(void)
{
    glo_save_t gs;
    /* Pack into pat_revert_buf (NEVER flare_store_buf == APP_STORE_BUF, which st_save overwrites in st_current!) */
    uint32_t off = pack_state_payload(pat_revert_buf, APP_STORE_PAYLOAD_MAX);
    pat_revert_valid = 0u;
    gs.magic = GLO_MAGIC;
    gs.glo = glo;
    (void)plat_store_save(OBJ_GLO, &gs, (uint32_t)sizeof(gs));
    if (off > 0u) (void)plat_store_save(OBJ_STATE, pat_revert_buf, off);
    dirty = 0u;
    glo_dirty = 0u;
}
void app_backup_hold(int on)  { backup_hold = (uint8_t)(on != 0); }
void app_backup_restored(void)
{
    work_log_clear_all();
    ui_ev_push(UIEV_LOAD_FLASH, 0u, 0, 0u);
}

/* ---------------------------------------------------------- Sequencer Engine --- */
static int cond_passes(uint8_t cond, uint32_t bar_cnt)
{
    if (cond >= N_COND) return 1;
    uint8_t b = COND_AB_B[cond];
    if (b > 0u) {
        return (bar_cnt % (uint32_t)b) == (uint32_t)(COND_AB_A[cond] - 1u);
    }
    if (cond == COND_100)   return 1;
    if (cond == COND_FILL)  return (plat_buttons() & (1u << B_REC)) != 0u;
    if (cond == COND_NFILL) return (plat_buttons() & (1u << B_REC)) == 0u;
    uint32_t r = seq_rng * 1664525u + 1013904223u;
    seq_rng = r;
    uint32_t pct = (r >> 16) % 100u;
    switch (cond) {
    case COND_90:  return pct < 90u;
    case COND_75:  return pct < 75u;
    case COND_50:  return pct < 50u;
    case COND_25:  return pct < 25u;
    case COND_10:  return pct < 10u;
    default: return 1;
    }
}

static void apply_bus_plocks(fx_cfg_t *fx, uint8_t lane, uint8_t step)
{
    uint8_t st = (uint8_t)(step & 127u);
    /* O(1) instant exit when bus step has no P-locks (saves 12,288 scans per 5.8 ms block!) */
    if (lane >= N_BUS || !(pat.steps[lane][st].flags & SF_PLOCK)) return;
    uint16_t k = pl_make_key(lane, st);
    uint32_t i, lim = pat.lock_hi;
    if (lim > MAX_PLOCKS) lim = MAX_PLOCKS;
    for (i = 0; i < lim; i++) {
        if (pat.locks[i].key != k) continue;
        uint8_t p = pat.locks[i].param;
        uint8_t v = (uint8_t)pat.locks[i].val;
        if (lane == BUS_FX1) {
            if (p >= PL_FX1_K1 && p <= PL_FX1_K4) fx->fx1_k[p - PL_FX1_K1] = v;
        } else if (lane == BUS_FX2) {
            if (p >= PL_FX2_K1 && p <= PL_FX2_K4) fx->fx2_k[p - PL_FX2_K1] = v;
        } else if (lane == BUS_MASTER) {
            if (p == PL_MST_DRIVE) fx->mst_drive = v;
            else if (p == PL_MST_THRESH) fx->mst_thresh = v;
            else if (p == PL_MST_REL) fx->mst_rel = v;
            else if (p == PL_MST_MIX) fx->mst_mix = v;
        }
    }
}

static inline float seq_tick_len(uint32_t tick_idx, float base_step, float sw)
{
    float sl = (tick_idx & 1u) ? (base_step * 2.0f * (1.0f - sw)) : (base_step * 2.0f * sw);
    return sl < 600.0f ? 600.0f : sl;
}

static void seq_exec_track_step(int l, uint8_t st_idx, uint32_t bar_cnt, float trk_interval)
{
    const track_cfg_t *tc = &pat.trk[l];
    uint8_t len = tc->seq_len;
    if (len < 1u) len = 1u;
    if (len > MAX_STEPS) len = MAX_STEPS;
    st_idx = (uint8_t)(st_idx % len);
    const step_t *st = &pat.steps[l][st_idx];
    int is_euc = (tc->seq_mode == SEQM_EUCLID);
    int do_trig = is_euc ? euclid_step_on(st_idx, len, tc->euc_pulses, tc->euc_rot)
                         : ((st->flags & SF_TRIG) != 0u);
    if (!do_trig) return;
    if (is_euc && tc->euc_prob < 100u) {
        uint32_t r = seq_rng * 1664525u + 1013904223u;
        seq_rng = r;
        if (((r >> 16) % 100u) >= (uint32_t)tc->euc_prob) return;
    }
    uint8_t cond = step_get_cond(st);
    if (!cond_passes(cond, bar_cnt)) return;

    float note = st->note > 0 ? (float)st->note : (float)tc->base_note;
    float vel = (float)(st->vel > 0u ? st->vel : 100u) * (1.0f / 127.0f);
    if (is_euc && tc->euc_accent > 0u) {
        vel = euclid_step_accent(tc, st_idx) ? 1.0f : (vel * 0.62f);
    } else if (st->flags & SF_ACCENT) {
        vel = vel * 1.25f > 1.0f ? 1.0f : vel * 1.25f;
    }
    voice_trigger(l, &pat, note, vel, (int)st_idx);

    /* Arm step RETRIG / ratchet (2x, 3x, 4x evenly spaced across trk_interval) */
    uint8_t rtrg = (st->flags & SF_RETRIG_MASK) >> SF_RETRIG_SHIFT;
    trk_sched_t *sc = &trk_sched[l];
    if (rtrg > 0u && trk_interval >= 512.0f) {
        float intv = trk_interval / (float)(rtrg + 1u);
        if (intv < 256.0f) intv = 256.0f;
        sc->retrig_left = rtrg;
        sc->retrig_step = st_idx;
        sc->retrig_note = note;
        sc->retrig_vel  = vel;
        sc->retrig_intv = intv;
        sc->retrig_rem  = intv;
    } else {
        sc->retrig_left = 0u;
    }
}

static void seq_fire_step(float base_step, float sw)
{
    int l;
    uint32_t next_tick = seq_tick_cnt + 1u;
    dbg_steps_in_blk++;

    for (l = 0; l < N_TRACKS; l++) {
        uint8_t len = pat.trk[l].seq_len;
        if (len < 1u) len = 1u;
        if (len > MAX_STEPS) len = MAX_STEPS;
        uint8_t div = pat.trk[l].clk_div;
        int advance = 1;
        if (div == DIV_1_2) advance = ((seq_tick_cnt & 1u) == 0u);
        else if (div == DIV_1_4) advance = ((seq_tick_cnt & 3u) == 0u);
        if (!advance) continue;

        float trk_intv = (div == DIV_1_4) ? (4.0f * base_step)
                       : (div == DIV_1_2) ? (2.0f * base_step)
                       : seq_tick_len(next_tick, base_step, sw);
        trk_sched_t *sc = &trk_sched[l];
        uint8_t st_idx = (uint8_t)(trk_step[l] % len);
        uint32_t cur_bar = trk_bar_cnt[l];
        uint8_t raw_mic = pat.steps[l][st_idx].cond_micro >> 4;
        if (raw_mic >= (uint8_t)N_MICRO) raw_mic = 7u;
        float mfrac = MICRO_FRAC[raw_mic]; /* -1/2 .. 0 .. +1/2 of a step */

        /* 1. Fire or schedule current grid step (skip if already fired via early look-ahead) */
        if (sc->early_done) {
            sc->early_done = 0u;
            if (sc->early_active) {
                sc->early_active = 0u;
                dbg_micro_early_cnt++;
                seq_exec_track_step(l, sc->early_step, sc->early_bar, sc->early_intv);
            }
        } else {
            if (sc->late_active) {
                sc->late_active = 0u;
                dbg_micro_late_cnt++;
                seq_exec_track_step(l, sc->late_step, sc->late_bar, sc->late_intv);
            }
            if (mfrac > 0.0f) {
                sc->late_active = 1u;
                sc->late_step   = st_idx;
                sc->late_bar    = cur_bar;
                sc->late_rem    = mfrac * trk_intv;
                sc->late_intv   = trk_intv;
            } else {
                seq_exec_track_step(l, st_idx, cur_bar, trk_intv);
            }
        }

        /* 2. Advance track step pointer */
        uint8_t next = (uint8_t)(st_idx + 1u);
        uint32_t next_bar = cur_bar;
        if (next >= len) { next = 0u; next_bar = cur_bar + 1u; trk_bar_cnt[l] = next_bar; }
        trk_step[l] = next;

        /* 3. Look-ahead for NEXT step: negative microtiming fires early before the next grid boundary */
        uint8_t next_raw_mic = pat.steps[l][next].cond_micro >> 4;
        if (next_raw_mic >= (uint8_t)N_MICRO) next_raw_mic = 7u;
        float next_mfrac = MICRO_FRAC[next_raw_mic];
        if (next_mfrac < 0.0f) {
            float early_dly = (1.0f + next_mfrac) * trk_intv;
            if (early_dly < 1.0f) early_dly = 1.0f;
            sc->early_active = 1u;
            sc->early_step   = next;
            sc->early_bar    = next_bar;
            sc->early_rem    = early_dly;
            sc->early_intv   = trk_intv;
            sc->early_done   = 1u;
        } else {
            sc->early_active = 0u;
            sc->early_done   = 0u;
        }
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
    int l;
    float fn = (float)n;
    if (!seq_running) {
        voice_set_seq_clock(0u, 0.0f, 0u);
        return;
    }
    /* 16th-note step duration in samples */
    float bpm = (float)(glo.tempo_bpm >= 20u ? glo.tempo_bpm : 120u);
    float base_step = (44100.0f * 15.0f) / bpm;
    float sw = (float)glo.swing * 0.01f; /* 0.50 .. 0.75 */
    voice_set_step_samples(base_step);

    if (seq_fire_now) {
        seq_fire_now = 0u;
        seq_phase = 0.0f;
        seq_fire_step(base_step, sw);
    }

    /* Advance pending per-track retrigs, late microtimed steps, and early look-ahead steps */
    for (l = 0; l < N_TRACKS; l++) {
        trk_sched_t *sc = &trk_sched[l];
        if (sc->retrig_left) {
            sc->retrig_rem -= fn;
            if (sc->retrig_rem <= 0.0f) {
                sc->retrig_left--;
                sc->retrig_rem += sc->retrig_intv;
                dbg_retrig_cnt++;
                voice_trigger(l, &pat, sc->retrig_note, sc->retrig_vel, (int)sc->retrig_step);
            }
        }
        if (sc->late_active) {
            sc->late_rem -= fn;
            if (sc->late_rem <= 0.0f) {
                sc->late_active = 0u;
                dbg_micro_late_cnt++;
                seq_exec_track_step(l, sc->late_step, sc->late_bar, sc->late_intv);
            }
        }
        if (sc->early_active) {
            sc->early_rem -= fn;
            if (sc->early_rem <= 0.0f) {
                sc->early_active = 0u;
                dbg_micro_early_cnt++;
                seq_exec_track_step(l, sc->early_step, sc->early_bar, sc->early_intv);
            }
        }
    }

    /* Swing shifts odd 16th notes */
    float step_len = seq_tick_len(seq_tick_cnt, base_step, sw);
    seq_phase += fn;
    if (seq_phase >= step_len) {
        seq_phase -= step_len;
        if (seq_phase >= step_len) seq_phase = 0.0f;
        seq_fire_step(base_step, sw);
        step_len = seq_tick_len(seq_tick_cnt, base_step, sw);
    }
    uint32_t cur_tick = (seq_tick_cnt > 0u) ? (seq_tick_cnt - 1u) : 0u;
    float cur_frac = (step_len > 1.0f) ? (seq_phase / step_len) : 0.0f;
    voice_set_seq_clock(cur_tick, cur_frac, 1u);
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
        voice_render_mask(&pat, glo.tempo_bpm, c2_trk_mask, c2_sel_trk, c2_vtmp,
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
            (void)voice_sync_kit(&pat);
            break;
        case UIEV_LOAD_FLASH:
            load_from_flash();
            (void)voice_sync_kit(&pat);
            break;
        case UIEV_PLAY_START: {
            float bpm = (float)(glo.tempo_bpm >= 20u ? glo.tempo_bpm : 120u);
            voice_set_step_samples((44100.0f * 15.0f) / bpm);
            voice_lfo_sync_play_start();
            memset(trk_step, 0, sizeof(trk_step));
            memset(trk_bar_cnt, 0, sizeof(trk_bar_cnt));
            memset(trk_sched, 0, sizeof(trk_sched));
            seq_tick_cnt = 0u;
            seq_phase = 0.0f;
            seq_fire_now = 1u;
            seq_running = 1u;
            break;
        }
        case UIEV_PLAY_STOP: {
            int t;
            seq_running = 0u;
            seq_fire_now = 0u;
            voice_set_seq_clock(0u, 0.0f, 0u);
            memset(trk_sched, 0, sizeof(trk_sched));
            for (t = 0; t < N_TRACKS; t++) voice_note_off(t);
            break;
        }
        case UIEV_PANIC:
            seq_running = 0u;
            seq_fire_now = 0u;
            voice_set_seq_clock(0u, 0.0f, 0u);
            memset(trk_sched, 0, sizeof(trk_sched));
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

/* 24-PPQN MIDI Clock (0xF8) / TRS Clock follower (Crescent f778826 sync_poll ring pattern) */
#define SYNC_RING 8u
static uint32_t sync_c[SYNC_RING], sync_t[SYNC_RING], sync_seen, sync_seen_ms, sync_bytes;
static uint8_t  sync_w, sync_n, sync_src;
static volatile uint32_t midi_clk_n, midi_clk_t;
static float    sync_hz, sync_bpm_f;

static void sync_poll(void)
{
    uint32_t t, c = plat_trs_clock(&t, &sync_bytes), now = plat_ms(), i;
    if (glo.clock_src == 1u) { /* MIDI 24-PPQN */
        uint32_t f = plat_lock();
        c = midi_clk_n; t = midi_clk_t;
        plat_unlock(f);
    }
    if (glo.clock_src != sync_src) { sync_src = glo.clock_src; sync_n = 0u; sync_seen = c; sync_bpm_f = (float)glo.tempo_bpm; return; }
    if (c == sync_seen) {
        if (sync_n && now - sync_seen_ms > 2000u) { sync_n = 0u; sync_hz = 0.0f; }
        return;
    }
    sync_seen = c;
    sync_seen_ms = now;
    sync_c[sync_w] = c; sync_t[sync_w] = t;
    sync_w = (uint8_t)((sync_w + 1u) % SYNC_RING);
    if (sync_n < SYNC_RING) sync_n++;
    sync_hz = 0.0f;
    for (i = sync_n; i > 1u; i--) {
        uint32_t o = (sync_w + SYNC_RING - i) % SYNC_RING, dt = t - sync_t[o];
        if (dt > 3000000u * PLAT_TICKS_PER_US || c == sync_c[o]) continue;
        sync_hz = (float)(c - sync_c[o]) * (float)(PLAT_TICKS_PER_US * 1000000u) / (float)dt;
        break;
    }
    if (glo.clock_src != 0u && sync_hz > 0.0f) {
        float ppqn = (glo.clock_src == 1u) ? 24.0f : 2.0f; /* MIDI: 24 ppqn; TRS: 2 ppqn (1/8 PO/Volca) */
        float bpm = fm_clampf(sync_hz * 60.0f / ppqn, 20.0f, 300.0f);
        if (sync_bpm_f < 20.0f || fm_fabsf(bpm - sync_bpm_f) > 4.0f) sync_bpm_f = bpm;
        else sync_bpm_f += (bpm - sync_bpm_f) * 0.3f;
        glo.tempo_bpm = (uint16_t)(sync_bpm_f + 0.5f);
    }
}

static void poll_midi_in(void)
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        /* USB-MIDI 32-bit packet: byte 0 = CIN (low nibble), byte 1 = status, byte 2 = d1, byte 3 = d2 */
        uint8_t st = (uint8_t)((pkt >> 8) & 0xFFu);
        uint8_t d1 = (uint8_t)((pkt >> 16) & 0x7Fu);
        uint8_t d2 = (uint8_t)((pkt >> 24) & 0x7Fu);
        (void)port;
        if (st == 0xF8u) { midi_clk_n++; midi_clk_t = plat_midi_in_t24(); continue; } /* 24-PPQN MIDI Clock */
        if (st == 0xFEu) continue; /* Active Sensing */
        if (st == 0xFAu) { /* MIDI Start */
            voice_lfo_sync_play_start();
            memset(trk_step, 0, sizeof(trk_step));
            memset(trk_bar_cnt, 0, sizeof(trk_bar_cnt));
            seq_tick_cnt = 0u; seq_phase = 0.0f; seq_fire_now = 1u; seq_running = 1u;
        } else if (st == 0xFCu) { /* MIDI Stop */
            seq_running = 0u;
            voice_set_seq_clock(0u, 0.0f, 0u);
        } else if (st == 0xFBu) { /* MIDI Continue */
            seq_running = 1u;
        } else if ((st & 0xF0u) == 0x90u && d2 > 0u) {
            uint8_t ch = (uint8_t)(st & 0x0Fu);
            int target = (glo.midi_ch == 0u) ? (int)(ch < N_TRACKS ? ch : last_trk) : (int)last_trk;
            if (glo.midi_ch == 0u || ch == (uint8_t)(glo.midi_ch - 1u)) {
                voice_midi_note_on(target, &pat, d1, (float)d2 * (1.0f / 127.0f));
            }
        } else if ((st & 0xF0u) == 0x80u || ((st & 0xF0u) == 0x90u && d2 == 0u)) {
            uint8_t ch = (uint8_t)(st & 0x0Fu);
            int target = (glo.midi_ch == 0u) ? (int)(ch < N_TRACKS ? ch : last_trk) : (int)last_trk;
            if (glo.midi_ch == 0u || ch == (uint8_t)(glo.midi_ch - 1u)) {
                voice_midi_note_off(target, d1);
            }
        }
    }
}

extern void lut_ram_init(void);

void app_init(void)
{
    lut_ram_init();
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
    glo.def_slot = 0u;
    glo.scale = SCALE_12TET;
    glo.scale_root = 0u;
    glo_sel = 0u;
    dismiss_hot_list();
    ui_clear_turned();
    {
        int ti;
        for (ti = 0; ti < N_TRACKS; ti++) {
            last_lxr_mch[ti] = MCH_LXR_DRUM;
            last_plaits_mch[ti] = MCH_PL_VA;
        }
    }
    /* Seed 16-slot OTA-safe flash pattern bank with factory grooves on first boot & pre-clean spares before audio */
    pat_bank_seed_factory_if_empty(&pat);
    pat_bank_gc_all_boot();
    flare_load_factory(&pat, 0);
    active_pat_slot = 1u;
    preset_cursor = 1u;
    screen = SCR_HOME;
    voice_init();
    fx_init();
    load_from_flash();
    voice_set_scale(glo.scale, glo.scale_root);
    plaits_voice_set_tempo((float)glo.tempo_bpm);
    work_log_gc_all_boot();
    (void)voice_sync_kit(&pat);
    fx_snap[0] = fx_snap[1] = pat.fx;
    fx_bpm_snap[0] = fx_bpm_snap[1] = glo.tempo_bpm;
    fx_two_cores = (plat_cpu2_set(1) == 0) ? 1u : 0u;
    boot_splash_until = plat_ms() + (plat_ota_just_booted() ? BOOT_SPLASH_OTA_MS : BOOT_SPLASH_MS);
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, t0, tv, prev = fx_cur ^ 1u;
    float gain = (float)master_q12 * (1.0f / 4096.0f);
    int handed = 0;
    int prev_valid;
    int kit_rebuilt;
    if (n > 256u) n = 256u;

    t0 = plat_ticks24();
    /* 1. Drain UI triggers / kit switches / panics BEFORE launching Core 2 */
    drain_ui_events();
    poll_midi_in();
    if (backup_hold) {
        for (i = 0; i < n; i++) { lr[2 * i] = 0; lr[2 * i + 1] = 0; }
        return;
    }

    kit_rebuilt = voice_sync_kit(&pat);
    dbg_steps_in_blk = 0u;
    /* Never fire step 0 in the same block as an arena rebuild -> eliminates startup CPU spikes! */
    if (!kit_rebuilt) {
        seq_tick_block(n);
    }
    if (dbg_steps_in_blk > dbg_max_steps_blk) dbg_max_steps_blk = dbg_steps_in_blk;

    prev_valid = (fx_n_snap[prev] == n);
    c2_trk_mask = 0u;
    c2_sel_trk  = (int)last_trk;
    c2_v_n      = n;

    /* 2. Plan Core 2 offload (FX(prev) + optimal subset of active tracks) and launch Core 2 in parallel! */
    if (fx_two_cores && plat_cpu2_on()) {
        c2_trk_mask = voice_plan_core2_mask(&pat, prof_fx_only_q8 >> 8);
        if (prev_valid || c2_trk_mask) {
            handed = plat_cpu2_run(core2_fx_job, prev);
            if (!handed) c2_trk_mask = 0u;
        }
    }

    /* 3. Core 1 renders its remaining tracks (~c2_trk_mask) in parallel with Core 2 */
    voice_render_mask(&pat, glo.tempo_bpm, (uint8_t)(~c2_trk_mask), (int)last_trk, c1_vtmp,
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
        plat_cpu2_sync();
    } else if (prev_valid) {
        core2_fx_job(prev);
        tv = plat_ticks24() - t0;
    }
    voice_publish_viz();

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

    /* Snapshot FX/Master config (with any active FX1/FX2/Master lane P-locks + track LFO bus mods) */
    fx_snap[fx_cur] = pat.fx;
    if (seq_running) {
        apply_bus_plocks(&fx_snap[fx_cur], BUS_FX1,    trk_step[BUS_FX1]);
        apply_bus_plocks(&fx_snap[fx_cur], BUS_FX2,    trk_step[BUS_FX2]);
        apply_bus_plocks(&fx_snap[fx_cur], BUS_MASTER, trk_step[BUS_MASTER]);
    }
    {
        fx_cfg_t *fx = &fx_snap[fx_cur];
        int t;
        for (t = 0; t < N_TRACKS; t++) {
            uint8_t d = pat.trk[t].lfo_dest;
            if (!ldest_is_bus(d)) continue;
            int32_t dv = (int32_t)(g_vviz.lfo_val[t] * 50.0f);
            if (!dv) continue;
            switch (d) {
            case LD_FX1_K1:  fx->fx1_k[0]   = (uint8_t)clamp((int32_t)fx->fx1_k[0]   + dv, 0, 100); break;
            case LD_FX1_K2:  fx->fx1_k[1]   = (uint8_t)clamp((int32_t)fx->fx1_k[1]   + dv, 0, 100); break;
            case LD_FX1_K3:  fx->fx1_k[2]   = (uint8_t)clamp((int32_t)fx->fx1_k[2]   + dv, 0, 100); break;
            case LD_FX1_K4:  fx->fx1_k[3]   = (uint8_t)clamp((int32_t)fx->fx1_k[3]   + dv, 0, 100); break;
            case LD_FX1_KA:
                if (fx->fx1_algo == FXA_TAPE_DLY) fx->fx1_tone = (uint8_t)clamp((int32_t)fx->fx1_tone + dv, 0, 100);
                else if (fx->fx1_algo == FXA_TRYAD) fx->fx1_sub = (uint8_t)clamp((int32_t)fx->fx1_sub + dv, 0, 100);
                break;
            case LD_FX1_RET: fx->fx1_ret    = (uint8_t)clamp((int32_t)fx->fx1_ret    + dv, 0, 100); break;
            case LD_FX2_DEC: fx->fx2_k[0]   = (uint8_t)clamp((int32_t)fx->fx2_k[0]   + dv, 0, 100); break;
            case LD_FX2_LO:  fx->fx2_k[1]   = (uint8_t)clamp((int32_t)fx->fx2_k[1]   + dv, 0, 100); break;
            case LD_FX2_HI:  fx->fx2_k[2]   = (uint8_t)clamp((int32_t)fx->fx2_k[2]   + dv, 0, 100); break;
            case LD_FX2_DIF: fx->fx2_k[3]   = (uint8_t)clamp((int32_t)fx->fx2_k[3]   + dv, 0, 100); break;
            case LD_FX2_WID: fx->fx2_width  = (uint8_t)clamp((int32_t)fx->fx2_width  + dv, 0, 100); break;
            case LD_FX2_RET: fx->fx2_ret    = (uint8_t)clamp((int32_t)fx->fx2_ret    + dv, 0, 100); break;
            case LD_MST_DRV: fx->mst_drive  = (uint8_t)clamp((int32_t)fx->mst_drive  + dv, 0, 100); break;
            case LD_MST_THR: fx->mst_thresh = (uint8_t)clamp((int32_t)fx->mst_thresh + dv, 0, 100); break;
            case LD_MST_MIX: fx->mst_mix    = (uint8_t)clamp((int32_t)fx->mst_mix    + dv, 0, 100); break;
            default: break;
            }
        }
    }
    fx_bpm_snap[fx_cur] = glo.tempo_bpm;
    fx_n_snap[fx_cur]   = n;

    /* 6. Commit previous block's completed FX + Master output to I2S/USB DMA (with smooth anti-pop flash ramp) */
    flash_audio_live = 1u;
    if (prev_valid) {
        float mg = flash_mute_gain;
        float mstep = flash_mute_req ? -(1.0f / 256.0f) : (mg < 1.0f ? (1.0f / 512.0f) : 0.0f);
        for (i = 0; i < n; i++) {
            float g = gain;
            if (mstep != 0.0f) {
                mg = fm_clampf(mg + mstep, 0.0f, 1.0f);
                g *= mg;
            } else if (mg < 1.0f) {
                g *= mg;
            }
            float l = buf_out_l[prev][i] * g;
            float r = buf_out_r[prev][i] * g;
            if (!(l == l)) { l = 0.0f; dbg_nan_cnt++; } else if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
            if (!(r == r)) { r = 0.0f; dbg_nan_cnt++; } else if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;
            lr[2 * i]     = (int32_t)(l * 8000000.0f);
            lr[2 * i + 1] = (int32_t)(r * 8000000.0f);
        }
        flash_mute_gain = mg;
    } else {
        for (i = 0; i < n; i++) { lr[2 * i] = 0; lr[2 * i + 1] = 0; }
    }
    fx_cur ^= 1u;
    audio_block_seq++;

    /* Per-core Performance telemetry for GLO PERF strip (fast-attack FX load for instant Core 2 balancing!) */
    {
        uint32_t budget = (uint32_t)((float)n * (float)PLAT_TICKS_PER_US * (1000000.0f / 44100.0f));
        if (budget) {
            uint32_t v_q8  = (uint32_t)((float)tv * 25600.0f / (float)budget);
            uint32_t f_q8  = (uint32_t)((float)fx_job_ticks * 25600.0f / (float)budget);
            uint32_t fo_q8 = (uint32_t)((float)fx_only_ticks * 25600.0f / (float)budget);
            prof_voice_q8   = (prof_voice_q8 * 15u + v_q8) >> 4;
            prof_fx_q8      = (prof_fx_q8    * 15u + f_q8) >> 4;
            if (fo_q8 > prof_fx_only_q8)
                prof_fx_only_q8 = (prof_fx_only_q8 + fo_q8) >> 1;
            else
                prof_fx_only_q8 = (prof_fx_only_q8 * 15u + fo_q8) >> 4;
            uint32_t c1_pct = v_q8 >> 8;
            uint32_t c2_pct = f_q8 >> 8;
            if (c1_pct > prof_c1_peak_pct) prof_c1_peak_pct = c1_pct;
            if (c2_pct > prof_c2_peak_pct) prof_c2_peak_pct = c2_pct;
            if (c1_pct >= 100u || c2_pct >= 100u) prof_late++;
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
static void draw_flare_logo_full(void)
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
    cv_text((240 - text_w(&FONT_M, APP_NAME)) / 2, 206, &FONT_M, APP_NAME, FL_ORANGE);
}

static void draw_flare_logo_half(int32_t ox, int32_t oy)
{
    int32_t x = 0, y = 0;
    uint32_t i;
    int bit = 0;
    for (i = 0; i < (uint32_t)sizeof(flare_logo_rle); i++) {
        uint8_t cnt = flare_logo_rle[i];
        while (cnt--) {
            if (bit) cv_pset(ox + (x >> 1), oy + (y >> 1), FL_ORANGE);
            if (++x >= FLARE_LOGO_W) { x = 0; y++; }
        }
        bit ^= 1;
    }
}

static void draw_boot_splash(void)
{
    if (plat_ota_just_booted()) {
        static const char U1[] = "FINISHING UPDATE", U2[] = "DO NOT UNPLUG";
        draw_flare_logo_half((240 - FLARE_LOGO_W / 2) / 2, 20);
        cv_text((240 - text_w(&FONT_M, APP_NAME)) / 2, 128, &FONT_M, APP_NAME, FL_ORANGE);
        cv_text((240 - text_w(&FONT_S, U1)) / 2, 174, &FONT_S, U1, FL_WHITE);
        cv_text((240 - text_w(&FONT_S, U2)) / 2, 198, &FONT_S, U2, FL_YELLOW);
        return;
    }
    draw_flare_logo_full();
}

void app_splash(void)
{
    cv_begin(240, 240, C_BLACK);
    draw_boot_splash();
    cv_blit(0, 0);
}

void app_ui_init(void)
{
    if (!g_sbank.count) sample_bank_init(&g_sbank);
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

static int find_track_white_idx(uint32_t k)
{
    int i;
    for (i = 0; i < 11; i++) if (TRACK_WHITE_KEYS[i] == k) return i;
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

/* Turning any lockable knob while holding an empty step key creates the trig with the P-lock in one gesture */
static void ensure_held_step_trig(uint8_t lane, int32_t sidx)
{
    if (lane >= N_BUS || sidx < 0 || sidx >= (int32_t)MAX_STEPS) return;
    step_t *st = &pat.steps[lane][sidx];
    if (!(st->flags & SF_TRIG)) {
        int is_euc = (lane < N_TRACKS && pat.trk[lane].seq_mode == SEQM_EUCLID);
        if (!is_euc) {
            st->flags |= SF_TRIG;
            if (st->vel == 0u) st->vel = 104u;
        }
    }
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
        ensure_held_step_trig(lane, held_step);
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
        ensure_held_step_trig(lane, held_step);
        held_step_plocked = 1u;
        dirty = 1u;
    } else {
        int32_t nv = clamp((int32_t)(*base) + delta, lo, hi);
        if (nv != (int32_t)(*base)) { *base = (int8_t)nv; dirty = 1u; }
    }
}

/* Alphabetical GLO menu rows (9 rows) */
enum {
    GLO_CLOCK = 0,
    GLO_LARGE_UI,
    GLO_MIDI_CH,
    GLO_PANIC,
    GLO_PERF,
    GLO_SCALE,
    GLO_SWING,
    GLO_TEMPO,
    GLO_VISUALS,
    N_GLO
};
static const char *const GLO_NAMES[N_GLO] = {
    "CLOCK", "LARGE UI", "MIDI CH", "PANIC", "PERF", "SCALE", "SWING", "TEMPO", "VISUALS"
};

/* ------------------------------------------- Crescent-Exact SAVE (PATTERNS) Logic --- */
static const char PRESET_ALPHA[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+/";
#define PRESET_ALPHA_N ((int)(sizeof(PRESET_ALPHA) - 1u))

static int preset_alpha_idx(char c)
{
    int i;
    for (i = 0; i < PRESET_ALPHA_N; i++)
        if (PRESET_ALPHA[i] == c) return i;
    return 0;
}

static void preset_fmt_num(char out[4], uint8_t n)
{
    out[0] = (char)('0' + (n / 10u));
    out[1] = (char)('0' + (n % 10u));
    out[2] = 0;
}

static void pb_capture_cur(void)
{
    uint32_t len = pat_pack_to_buf(pat_revert_buf, PAT_SLOT_MAX, &pat, pat.name);
    if (len > 0u) {
        pat_revert_len = len;
        pat_revert_slot = active_pat_slot;
        pat_revert_valid = 1u;
    }
}

static void pb_revert(void)
{
    if (!pat_revert_valid) return;
    uint32_t f = plat_lock();
    int rc = pat_unpack_from_buf(pat_revert_buf, pat_revert_len, &pat);
    if (rc == 0) active_pat_slot = pat_revert_slot;
    plat_unlock(f);
    if (rc == 0) {
        ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
        (void)save_working_to_flash(1);
    }
    dirty = 0u;
    clamp_step_page();
}

static void preset_load_init_live(void)
{
    uint32_t f = plat_lock();
    flare_load_init(&pat);
    active_pat_slot = 0u;
    plat_unlock(f);
    ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
    (void)save_working_to_flash(1);
    dirty = 0u;
    clamp_step_page();
}

static int preset_load_slot_live(uint8_t idx0)
{
    pat_slot_hdr_t h;
    if (!pat_bank_read_hdr(idx0, &h)) return -1;
    uint8_t phys = pat_phys[idx0];
    if (phys >= PAT_PHYS_COUNT) return -1;
    if (pat_flash_read(pat_phys_addr(phys), flare_store_buf, h.total_len) != 0) return -1;
    uint32_t f = plat_lock();
    int rc = pat_unpack_from_buf(flare_store_buf, h.total_len, &pat);
    if (rc == 0) active_pat_slot = (uint8_t)(idx0 + 1u);
    plat_unlock(f);
    if (rc == 0) {
        ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
        (void)save_working_to_flash(1);
        dirty = 0u;
        clamp_step_page();
    }
    return rc;
}

static void preset_load_default_live(char out_lbl[16])
{
    if (glo.def_slot >= 1u && glo.def_slot <= PAT_BANK_COUNT) {
        if (preset_load_slot_live((uint8_t)(glo.def_slot - 1u)) == 0) {
            str_set(out_lbl, pat.name);
            return;
        }
    }
    preset_load_init_live();
    str_set(out_lbl, "INIT PATCH");
}

static void preset_enter_rename(uint8_t idx0)
{
    pat_slot_hdr_t h;
    uint32_t i, n = 0u;
    if (!pat_bank_read_hdr(idx0, &h)) { show_toast("EMPTY SLOT"); return; }
    while (n < PAT_NAME_MAX && h.name[n]) { preset_ren_buf[n] = h.name[n]; n++; }
    for (i = n; i < PAT_NAME_MAX; i++) preset_ren_buf[i] = ' ';
    preset_ren_buf[PAT_NAME_MAX] = 0;
    preset_ren_pos = 0u;
    preset_renaming = 1u;
    preset_confirm = 0u;
}

static void preset_screen_save_btn(uint32_t now)
{
    char nbuf[4], msg[24];
    if (preset_renaming) {
        if (preset_cursor >= 1u && preset_cursor <= PAT_BANK_COUNT) {
            uint8_t idx0 = (uint8_t)(preset_cursor - 1u);
            int rc = pat_bank_rename(idx0, preset_ren_buf);
            if (rc == 0) {
                pat_slot_hdr_t h;
                if (pat_bank_read_hdr(idx0, &h)) {
                    if (active_pat_slot == preset_cursor) {
                        memcpy(pat.name, h.name, sizeof(pat.name));
                        (void)save_working_to_flash(1);
                    }
                    str_set(msg, "REN "); str_append(msg, h.name); show_toast(msg);
                } else {
                    show_toast("RENAMED");
                }
            } else {
                show_toast("RENAME ERR");
            }
        }
        preset_renaming = 0u;
        return;
    }
    if (preset_cursor == 0u) {
        preset_confirm = 0u;
        show_toast("CANNOT SAVE INIT");
        return;
    }
    {
        uint8_t idx0 = (uint8_t)(preset_cursor - 1u);
        pat_slot_hdr_t h;
        int occ = pat_bank_read_hdr(idx0, &h);
        preset_fmt_num(nbuf, preset_cursor);
        if (preset_confirm == 2u) {
            preset_confirm = 0u;
            int rc = pat_bank_clear(idx0);
            if (rc == 0) {
                if (glo.def_slot == preset_cursor) { glo.def_slot = 0u; mark_glo_dirty(); }
                if (active_pat_slot == preset_cursor) active_pat_slot = 0u;
                str_set(msg, "CLEARED "); str_append(msg, nbuf); show_toast(msg);
            } else {
                show_toast("CLEAR ERR");
            }
            return;
        }
        if (preset_confirm == 1u || !occ) {
            const char *keep_name = (occ && h.name[0]) ? h.name : pat.name;
            preset_confirm = 0u;
            int rc = pat_bank_store(idx0, &pat, keep_name);
            if (rc == 0) {
                active_pat_slot = preset_cursor;
                if (pat_bank_read_hdr(idx0, &h)) memcpy(pat.name, h.name, sizeof(pat.name));
                (void)save_working_to_flash(1);
                str_set(msg, "STORED "); str_append(msg, pat.name); show_toast(msg);
            } else {
                show_toast("STORE ERR");
            }
            return;
        }
        /* Occupied slot: require confirmation press (exact Crescent!) */
        preset_confirm = 1u;
        preset_confirm_at = now;
    }
}

static uint8_t preset_step_default_slot(uint8_t cur, int32_t e)
{
    int dir = e > 0 ? 1 : -1;
    int32_t n = e > 0 ? e : -e;
    int32_t s = (int32_t)cur, k, step;
    for (k = 0; k < n; k++) {
        for (step = 0; step < (int32_t)PAT_BANK_COUNT + 1; step++) {
            pat_slot_hdr_t h;
            s = (s + dir + (int32_t)PAT_BANK_COUNT + 1) % ((int32_t)PAT_BANK_COUNT + 1);
            if (s == 0 || pat_bank_read_hdr((uint8_t)(s - 1), &h)) break;
        }
    }
    return (uint8_t)s;
}

static void handle_save_encoders(int32_t e_pre, int32_t e_sel, int32_t e_alg, const int32_t e_k[4])
{
    uint32_t now = plat_ms();
    char msg[24];
    if (preset_renaming) {
        if (e_k[0]) {
            preset_ren_pos = (uint8_t)clamp((int32_t)preset_ren_pos + e_k[0], 0, (int32_t)PAT_NAME_MAX - 1);
        }
        if (e_k[1] || e_pre) {
            int32_t d = e_k[1] ? e_k[1] : e_pre;
            int cur = preset_alpha_idx(preset_ren_buf[preset_ren_pos]);
            int next = (cur + (int)d) % PRESET_ALPHA_N;
            if (next < 0) next += PRESET_ALPHA_N;
            preset_ren_buf[preset_ren_pos] = PRESET_ALPHA[next];
        }
        if (e_k[2]) {
            preset_ren_buf[preset_ren_pos] = ' ';
            if (e_k[2] < 0 && preset_ren_pos > 0u) preset_ren_pos--;
        }
        if (e_k[3]) {
            uint32_t i;
            for (i = preset_ren_pos; i < PAT_NAME_MAX; i++) preset_ren_buf[i] = ' ';
        }
        return;
    }
    if (e_pre || e_k[0]) {
        int32_t d = e_pre ? e_pre : e_k[0];
        int v = ((int)preset_cursor + (int)d) % (int)(PAT_BANK_COUNT + 1u);
        if (v < 0) v += (int)(PAT_BANK_COUNT + 1u);
        preset_cursor = (uint8_t)v;
        preset_confirm = 0u;
    }
    if (e_sel) {
        pat_slot_hdr_t h;
        glo.def_slot = preset_step_default_slot(glo.def_slot, e_sel);
        mark_glo_dirty();
        if (glo.def_slot == 0u) show_toast("TPL INIT");
        else if (pat_bank_read_hdr((uint8_t)(glo.def_slot - 1u), &h)) {
            str_set(msg, "TPL "); str_append(msg, h.name); show_toast(msg);
        }
    }
    if (e_alg) {
        /* Jump by banks of 4 slots: 0 -> 1 -> 5 -> 9 -> 13 -> 0 */
        int32_t bank = preset_cursor == 0u ? 0 : (1 + ((int32_t)preset_cursor - 1) / 4);
        bank = (bank + (e_alg > 0 ? 1 : -1) + 5) % 5;
        preset_cursor = bank == 0 ? 0u : (uint8_t)((bank - 1) * 4 + 1);
        preset_confirm = 0u;
    }
    if (e_k[1]) {
        preset_confirm = 0u;
        if (e_k[1] > 0) {
            if (preset_cursor == 0u) {
                preset_load_init_live();
                show_toast("LOADED INIT");
            } else if (preset_load_slot_live((uint8_t)(preset_cursor - 1u)) == 0) {
                str_set(msg, "LOAD "); str_append(msg, pat.name); show_toast(msg);
            } else {
                show_toast("EMPTY SLOT");
            }
        } else if (pat_revert_valid) {
            pb_revert();
            show_toast("REVERTED");
        }
    }
    if (e_k[2]) {
        if (preset_cursor == 0u) show_toast("CANNOT REN INIT");
        else preset_enter_rename((uint8_t)(preset_cursor - 1u));
    }
    if (e_k[3]) {
        if (e_k[3] < 0) {
            if (preset_confirm != 0u) preset_confirm = 0u;
        } else if (preset_cursor >= 1u && preset_cursor <= PAT_BANK_COUNT) {
            pat_slot_hdr_t h;
            if (pat_bank_read_hdr((uint8_t)(preset_cursor - 1u), &h)) {
                preset_confirm = 2u;
                preset_confirm_at = now;
            } else {
                char tpl_lbl[16];
                preset_load_default_live(tpl_lbl);
                str_set(msg, "NEW "); str_append(msg, tpl_lbl); show_toast(msg);
            }
        }
    }
}

static void handle_encoders(void)
{
    int32_t e_sel = plat_enc(EN_SELECT);
    int32_t e_alg = plat_enc(EN_ALGO);
    int32_t e_pre = plat_enc(EN_PRESET);
    int32_t e_k[4];
    int i;
    uint32_t tnow = plat_ms();
    if (!tnow) tnow = 1u;
    for (i = 0; i < 4; i++) e_k[i] = plat_enc(EN_K1 + i);

    if (e_sel) ui_turned_at[EN_SELECT] = tnow;
    if (e_alg) ui_turned_at[EN_ALGO]   = tnow;
    if (e_pre) ui_turned_at[EN_PRESET] = tnow;
    for (i = 0; i < 4; i++) {
        if (e_k[i]) ui_turned_at[EN_K1 + i] = tnow;
    }

    if (e_k[0] || e_k[1] || e_k[2] || e_k[3]) dismiss_hot_list();

    track_cfg_t *tc = &pat.trk[last_trk];

    if (screen == SCR_SAVE) {
        handle_save_encoders(e_pre, e_sel, e_alg, e_k);
        return;
    }

    if (screen == SCR_GLO) {
        if (e_pre != 0) glo_sel = (uint8_t)((glo_sel + N_GLO + (e_pre > 0 ? 1 : -1)) % N_GLO);
        if (glo_sel == GLO_SCALE) {
            int32_t r = e_k[2] ? e_k[2] : e_alg;
            int32_t s = e_sel ? e_sel : (e_k[3] ? e_k[3] : (e_k[0] ? e_k[0] : e_k[1]));
            int chg = 0;
            if (r != 0) {
                int nr = ((int)glo.scale_root + (int)r) % 12;
                if (nr < 0) nr += 12;
                glo.scale_root = (uint8_t)nr;
                chg = 1;
            }
            if (s != 0) {
                int ns = ((int)glo.scale + (int)s) % N_SCALE;
                if (ns < 0) ns += N_SCALE;
                glo.scale = (uint8_t)ns;
                chg = 1;
            }
            if (chg) {
                uint32_t f = plat_lock();
                voice_set_scale(glo.scale, glo.scale_root);
                plat_unlock(f);
                mark_glo_dirty();
            }
            return;
        }
        int32_t d = e_sel ? e_sel : (e_k[3] ? e_k[3] : (e_k[0] ? e_k[0] : (e_k[1] ? e_k[1] : (e_k[2] ? e_k[2] : e_alg))));
        if (d != 0) {
            int persist = 1;
            switch (glo_sel) {
            case GLO_CLOCK:    glo.clock_src = (uint8_t)((glo.clock_src + 3u + (d > 0 ? 1u : 2u)) % 3u); break;
            case GLO_LARGE_UI: glo.large_ui ^= 1u; ui_clear_turned(); break;
            case GLO_MIDI_CH:  glo.midi_ch = (uint8_t)((glo.midi_ch + 17u + (d > 0 ? 1u : 16u)) % 17u); break;
            case GLO_PANIC:    app_panic(); show_toast("PANIC"); persist = 0; break;
            case GLO_PERF:     prof_c1_peak_pct = 0u; prof_c2_peak_pct = 0u; prof_late = 0u; persist = 0; break;
            case GLO_SWING:    glo.swing = (uint8_t)clamp((int32_t)glo.swing + d, 50, 75); break;
            case GLO_TEMPO:    glo.tempo_bpm = (uint16_t)clamp((int32_t)glo.tempo_bpm + d, 20, 300); break;
            case GLO_VISUALS:  glo.visuals ^= 1u; break;
            default:           persist = 0; break;
            }
            if (persist) mark_glo_dirty();
        }
        return;
    }

    /* Crescent-consistent knob conventions across every screen:
     *   PRESET = screen primary Type / Instrument / FX / Mode (NEVER switches patterns on HOME!)
     *   ALGO   = top-left KA knob (Sub-instrument / Sync / Div / Choke / Route / Tempo)
     *   SELECT = mid-left KS knob (Pitch / Dest / Length / Curve / Flt Env / Return / Swing) */
    if (screen == SCR_HOME) {
        /* PRESET intentionally inert on HOME: pattern loading/switching ONLY on SAVE screen! */
        if (e_alg != 0) { dismiss_hot_list(); glo.tempo_bpm = (uint16_t)clamp((int32_t)glo.tempo_bpm + e_alg, 20, 300); mark_glo_dirty(); }
        if (e_sel != 0) { dismiss_hot_list(); glo.swing = (uint8_t)clamp((int32_t)glo.swing + e_sel, 50, 75); mark_glo_dirty(); }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_LEVEL,  &tc->level,  e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_s8_lockable(last_trk, PL_PAN,    &tc->pan,    e_k[1] * 2, -50, 50);
        if (e_k[2]) edit_u8_lockable(last_trk, PL_SEND_A, &tc->send_a, e_k[2] * 2, 0, 100);
        if (e_k[3]) edit_u8_lockable(last_trk, PL_SEND_B, &tc->send_b, e_k[3] * 2, 0, 100);
    } else if (screen == SCR_EDIT) {
        if (e_pre != 0) {
            uint8_t prev_mch = tc->machine;
            if (tc->machine >= MCH_LXR_CYM && tc->machine <= MCH_LXR_SNARE) last_lxr_mch[last_trk] = tc->machine;
            else if (mch_is_plaits(tc->machine)) last_plaits_mch[last_trk] = tc->machine;
            uint8_t fam = (uint8_t)((osc_family_of(tc->machine) + N_OSCFAM + (e_pre > 0 ? 1 : -1)) % N_OSCFAM);
            switch (fam) {
            case OSCFAM_DRYAD:  tc->machine = MCH_DRYAD; break;
            case OSCFAM_LXR:    tc->machine = last_lxr_mch[last_trk]; break;
            case OSCFAM_PLAITY: tc->machine = last_plaits_mch[last_trk]; break;
            case OSCFAM_RAINS:  tc->machine = MCH_RAINS; break;
            case OSCFAM_RIFTIA: tc->machine = MCH_RIFTIA; break;
            case OSCFAM_RINGY:  tc->machine = MCH_RINGY; break;
            case OSCFAM_SAMPLE: tc->machine = MCH_SAMPLE; break;
            case OSCFAM_SWARMZ: tc->machine = MCH_SWARMZ; break;
            default:            tc->machine = MCH_TRYAD; break;
            }
            if (tc->machine == MCH_SWARMZ && (tc->sub == 0u || tc->sub > 100u)) tc->sub = 25u;
            else if (tc->machine == MCH_RIFTIA && tc->sub > 100u) tc->sub = 25u;
            else if (tc->machine == MCH_RAINS && tc->sub > 100u) tc->sub = 50u;
            else if ((tc->machine == MCH_DRYAD || tc->machine == MCH_TRYAD) && tc->sub > 100u) tc->sub = 0u;
            else if (tc->machine == MCH_RINGY && tc->sub >= 4u) tc->sub = 0u;
            else if (tc->machine == MCH_SAMPLE) {
                if (tc->sub >= (g_sbank.count ? g_sbank.count : 12u)) tc->sub = 0u;
                if (prev_mch != MCH_SAMPLE) {
                    tc->k[0] = 50; tc->k[1] = 0; tc->k[2] = 100; tc->decay = 100;
                }
            }
            ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
            touch_hot_list(HL_MCH);
            dirty = 1u;
        }
        if (e_sel != 0) {
            dismiss_hot_list();
            edit_s8_lockable(last_trk, PL_TUNE, &tc->tune, e_sel, -24, 24);
        }
        if (e_alg != 0) {
            if (tc->machine >= MCH_LXR_CYM && tc->machine <= MCH_LXR_SNARE) {
                int pos = 0, li;
                for (li = 0; li < N_LXR_SUB; li++) if (LXR_SUB_MCH[li] == tc->machine) { pos = li; break; }
                tc->machine = LXR_SUB_MCH[(pos + N_LXR_SUB + (e_alg > 0 ? 1 : -1)) % N_LXR_SUB];
                last_lxr_mch[last_trk] = tc->machine;
                ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
                touch_hot_list(HL_LXR_SUB);
                dirty = 1u;
            } else if (mch_is_plaits(tc->machine)) {
                int pos = mch_plaits_sub_idx(tc->machine);
                int next = (pos + (int)e_alg) % N_PL_SUB;
                if (next < 0) next += N_PL_SUB;
                tc->machine = PL_SUB_MCH[next];
                last_plaits_mch[last_trk] = tc->machine;
                ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
                touch_hot_list(HL_PLAITY_SUB);
                dirty = 1u;
            } else if (tc->machine == MCH_SAMPLE) {
                int32_t ns = (int32_t)(g_sbank.count ? g_sbank.count : 12u);
                if (held_step >= 0) {
                    int8_t cur;
                    int32_t base_s = plock_get(&pat, last_trk, (uint8_t)held_step, PL_SUB, &cur)
                                   ? (int32_t)(uint8_t)cur : (int32_t)tc->sub;
                    uint8_t v = (uint8_t)((base_s + ns + (e_alg > 0 ? 1 : -1)) % ns);
                    plock_set(&pat, last_trk, (uint8_t)held_step, PL_SUB, (int8_t)v);
                    ensure_held_step_trig(last_trk, held_step);
                    held_step_plocked = 1u;
                } else {
                    tc->sub = (uint8_t)((tc->sub + ns + (e_alg > 0 ? 1 : -1)) % ns);
                    if (tc->smpl_mode != SMODE_PLAY) sample_gran_prepare(&g_sbank, tc->sub);
                }
                touch_hot_list(HL_SAMPLE);
                dirty = 1u;
            } else if (tc->machine == MCH_RINGY) {
                /* Step Ringy models in strict alphabetical order: FM VOICE(3), MODAL(0), STRING(2), SYMPATH(1) */
                static const uint8_t RORD[4] = { 3u, 0u, 2u, 1u };
                int pos = 0, ri;
                for (ri = 0; ri < 4; ri++) if (RORD[ri] == (tc->sub & 3u)) { pos = ri; break; }
                tc->sub = RORD[(pos + 4 + (e_alg > 0 ? 1 : -1)) & 3];
                ui_ev_push(UIEV_SYNC_KIT, 0u, 0, 0u);
                touch_hot_list(HL_RINGY_SUB);
                dirty = 1u;
            } else {
                dismiss_hot_list();
                edit_u8_lockable(last_trk, PL_SUB, &tc->sub, e_alg * 2, 0, 100);
            }
        }
        for (i = 0; i < 4; i++) {
            if (e_k[i]) {
                int32_t step = e_k[i] * 2;
                if (tc->machine == MCH_SWARMZ && i == 1) {
                    /* Fine 1% resolution in sculpted low Swarmz SPREAD unison zone (0..28%) */
                    int8_t lv = 0;
                    int32_t cur_v = (held_step >= 0 && plock_get(&pat, last_trk, (uint8_t)held_step, PL_K2, &lv))
                                  ? (int32_t)(uint8_t)lv : (int32_t)tc->k[1];
                    if (cur_v < 28 || (cur_v == 28 && e_k[i] < 0)) step = e_k[i];
                }
                edit_u8_lockable(last_trk, (uint8_t)(PL_K1 + i), &tc->k[i], step, 0, 100);
            }
        }
    } else if (screen == SCR_ENV) {
        if (e_pre != 0) {
            tc->env_mode = (uint8_t)((tc->env_mode + N_EMODE + (e_pre > 0 ? 1 : -1)) % N_EMODE);
            touch_hot_list(HL_EMODE);
            dirty = 1u;
        }
        if (e_alg != 0) {
            dismiss_hot_list();
            tc->choke = (uint8_t)clamp((int32_t)tc->choke + (e_alg > 0 ? 1 : -1), 0, 2);
            dirty = 1u;
        }
        if (e_sel != 0) {
            dismiss_hot_list();
            tc->env_curve = (uint8_t)clamp((int32_t)tc->env_curve + e_sel * 3, 0, 100);
            dirty = 1u;
        }
        if (e_k[0]) edit_u8_lockable(last_trk, PL_ATK,   &tc->atk,   e_k[0] * 2, 0, 100);
        if (e_k[1]) edit_u8_lockable(last_trk, PL_HOLD,  &tc->hold,  e_k[1] * 2, 0, 100);
        if (e_k[2]) edit_u8_lockable(last_trk, PL_DECAY, &tc->decay, e_k[2] * 2, 0, 100);
        if (e_k[3]) edit_u8_lockable(last_trk, PL_LEVEL, &tc->level, e_k[3] * 2, 0, 100);
    } else if (screen == SCR_FLT) {
        if (e_pre != 0) {
            int was_bip = flt_is_bipolar_reso(tc->flt_type);
            tc->flt_type = (uint8_t)((tc->flt_type + N_FLT + (e_pre > 0 ? 1 : -1)) % N_FLT);
            int now_bip = flt_is_bipolar_reso(tc->flt_type);
            if (!was_bip && now_bip) tc->reso = (uint8_t)(50u + (tc->reso >> 1));
            else if (was_bip && !now_bip) {
                int32_t d = (int32_t)tc->reso - 50;
                tc->reso = (uint8_t)((d < 0 ? -d : d) * 2);
            }
            touch_hot_list(HL_FLT);
            dirty = 1u;
        }
        if (e_alg != 0) { dismiss_hot_list(); edit_u8_lockable(last_trk, PL_GLIDE, &tc->glide, e_alg * 2, 0, 100); }
        if (e_sel != 0) { dismiss_hot_list(); tc->flt_keytrk = (uint8_t)clamp((int32_t)tc->flt_keytrk + e_sel * 3, 0, 100); dirty = 1u; }
        if (e_k[0]) {
            static uint32_t cutoff_last_ms;
            uint32_t now = plat_ms(), dt = now - cutoff_last_ms;
            int32_t step = (dt < 28u) ? 6 : ((dt < 75u) ? 4 : 2);
            cutoff_last_ms = now;
            edit_u8_lockable(last_trk, PL_CUTOFF, &tc->cutoff, e_k[0] * step, 0, 100);
        }
        if (e_k[1]) edit_u8_lockable(last_trk, PL_RESO,    &tc->reso,    e_k[1] * 2, 0, 100);
        if (e_k[2]) edit_u8_lockable(last_trk, PL_FLT_ENV, &tc->flt_env, e_k[2] * 2, 0, 100);
        if (e_k[3]) edit_u8_lockable(last_trk, PL_FLT_DEC, &tc->flt_dec, e_k[3] * 2, 0, 100);
    } else if (screen == SCR_TFX) {
        if (e_pre != 0) {
            tc->bark_mode = (uint8_t)((tc->bark_mode + N_BARK + (e_pre > 0 ? 1 : -1)) % N_BARK);
            touch_hot_list(HL_BARK);
            dirty = 1u;
        }
        if (e_alg != 0) { dismiss_hot_list(); tc->bark_flags ^= 1u; dirty = 1u; }
        if (e_sel != 0) { dismiss_hot_list(); edit_u8_lockable(last_trk, PL_BARK_RM, &tc->bark_rm_mix, e_sel * 2, 0, 100); }
        if (!tfx_page) {
            if (e_k[0]) edit_u8_lockable(last_trk, PL_DRIVE,     &tc->drive,      e_k[0] * 2, 0, 100);
            if (e_k[1]) edit_u8_lockable(last_trk, PL_BARK_LVL,  &tc->bark_level, e_k[1] * 2, 0, 100);
            if (e_k[2]) edit_u8_lockable(last_trk, PL_BARK_BIAS, &tc->bark_bias,  e_k[2] * 2, 0, 100);
            if (e_k[3]) edit_u8_lockable(last_trk, PL_BARK_TONE, &tc->bark_tone,  e_k[3] * 2, 0, 100);
        } else {
            if (e_k[0]) { tc->bark_rm_freq = (uint8_t)clamp((int32_t)tc->bark_rm_freq + e_k[0] * 2, 0, 100); dirty = 1u; }
            if (e_k[1]) { tc->bark_rm_wave = (uint8_t)clamp((int32_t)tc->bark_rm_wave + e_k[1] * 3, 0, 100); dirty = 1u; }
            if (e_k[2]) { tc->bark_flags ^= 2u; dirty = 1u; }
            if (e_k[3]) edit_u8_lockable(last_trk, PL_DRIVE, &tc->drive, e_k[3] * 2, 0, 100);
        }
    } else if (screen == SCR_LFO) {
        /* Exact Crescent 5-shape LFO: PRESET=Shape (ASR/SQUARE/STEPS/TRIANGLE/WARBLY), SELECT=Dest picker, K4=Depth/Spread */
        uint8_t sh = tc->lfo_wave < N_LW ? tc->lfo_wave : LW_TRI;
        if (e_pre != 0) {
            tc->lfo_wave = (uint8_t)((sh + N_LW + (e_pre > 0 ? 1 : -1)) % N_LW);
            touch_hot_list(HL_LFO_WAVE);
            dirty = 1u;
        }
        if (e_sel != 0) {
            tc->lfo_dest = (uint8_t)((tc->lfo_dest + N_LDEST + (e_sel > 0 ? 1 : -1)) % N_LDEST);
            touch_hot_list(HL_LFO_DEST);
            dirty = 1u;
        }
        if (e_k[3]) {
            /* Fine 1% resolution near 0 (|depth| <= 10%) for musical pitch cents & subtle modulation */
            int32_t cur = (int32_t)tc->lfo_depth;
            int32_t step = (cur >= -10 && cur <= 10) ? e_k[3] : (e_k[3] * 2);
            int32_t lo = (sh == LW_WARBLY) ? 0 : -100;
            edit_s8_lockable(last_trk, PL_LFO_DEPTH, &tc->lfo_depth, step, lo, 100);
        }
        if (sh == LW_STEPS) {
            /* STEPS: KA=LENGTH(1..16), K1=RATE(7 divs), K2=VALUE(-100..+100%), K3=STEP(1..LEN), K4=DEPTH */
            uint8_t L = (tc->lfo_st_len >= 1u && tc->lfo_st_len <= 16u) ? tc->lfo_st_len : 8u;
            if (e_alg != 0) {
                dismiss_hot_list();
                tc->lfo_st_len = (uint8_t)clamp((int32_t)L + e_alg, 1, 16);
                if (lfo_st_cur_trk[last_trk] >= tc->lfo_st_len) lfo_st_cur_trk[last_trk] = (uint8_t)(tc->lfo_st_len - 1u);
                dirty = 1u;
            }
            if (e_k[0]) {
                int di = ((int)tc->lfo_rate * (N_LFODIV - 1) + 50) / 100;
                di = clamp(di + (e_k[0] > 0 ? 1 : -1), 0, N_LFODIV - 1);
                tc->lfo_rate = (uint8_t)((di * 100 + (N_LFODIV - 1) / 2) / (N_LFODIV - 1));
                dirty = 1u;
            }
            if (e_k[1]) {
                uint8_t cur_s = lfo_st_cur_trk[last_trk] % L;
                tc->lfo_st_val[cur_s] = (int8_t)clamp((int32_t)tc->lfo_st_val[cur_s] + e_k[1] * 4, -100, 100);
                dirty = 1u;
            }
            if (e_k[2]) {
                lfo_st_cur_trk[last_trk] = (uint8_t)clamp((int32_t)lfo_st_cur_trk[last_trk] + e_k[2], 0, (int32_t)L - 1);
            }
        } else if (sh == LW_WARBLY) {
            /* WARBLY: KA=LENGTH(1..64), K1=RATE(hybrid SYNC/FREE), K2=DEJA VU, K3=BIAS, K4=SPREAD */
            uint8_t L = (tc->lfo_mb_len >= 1u && tc->lfo_mb_len <= MARBLES_MAX_LEN) ? tc->lfo_mb_len : 8u;
            if (e_alg != 0) {
                dismiss_hot_list();
                tc->lfo_mb_len = (uint8_t)clamp((int32_t)L + e_alg, 1, MARBLES_MAX_LEN);
                dirty = 1u;
            }
            if (e_k[0]) edit_u8_lockable(last_trk, PL_LFO_RATE, &tc->lfo_rate, e_k[0], 0, 100);
            if (e_k[1]) {
                /* Fine 1% Deja Vu stepping across center 25%..75% lock notch (exact Crescent step_dejavu) */
                int32_t dv = (int32_t)tc->lfo_mb_dv;
                int32_t st = (dv >= 25 && dv <= 75) ? e_k[1] : (e_k[1] * 2);
                tc->lfo_mb_dv = (uint8_t)clamp(dv + st, 0, 100);
                dirty = 1u;
            }
            if (e_k[2]) {
                tc->lfo_mb_bias = (uint8_t)clamp((int32_t)tc->lfo_mb_bias + e_k[2] * 2, 0, 100);
                dirty = 1u;
            }
        } else if (sh == LW_ASR) {
            /* ASR: KA=MODE(5 modes), K1=ATK, K2=SUS, K3=REL, K4=DEPTH */
            if (e_alg != 0) {
                dismiss_hot_list();
                tc->lfo_mode = (uint8_t)clamp((int32_t)tc->lfo_mode + (e_alg > 0 ? 1 : -1), 0, N_LMODE - 1);
                voice_lfo_reset((int)last_trk);
                dirty = 1u;
            }
            if (e_k[0]) { tc->lfo_asr_a = (uint8_t)clamp((int32_t)tc->lfo_asr_a + e_k[0] * 2, 0, 100); dirty = 1u; }
            if (e_k[1]) { tc->lfo_asr_s = (uint8_t)clamp((int32_t)tc->lfo_asr_s + e_k[1] * 2, 0, 100); dirty = 1u; }
            if (e_k[2]) { tc->lfo_asr_r = (uint8_t)clamp((int32_t)tc->lfo_asr_r + e_k[2] * 2, 0, 100); dirty = 1u; }
        } else {
            /* TRIANGLE / SQUARE: KA=CLOCK(HZ/SYNC), K1=RATE(Hz or 16-div sync), K2=MODE(5 modes), K3=FADE, K4=DEPTH */
            if (e_alg != 0) {
                dismiss_hot_list();
                tc->lfo_sync ^= 1u;
                dirty = 1u;
            }
            if (e_k[0]) {
                if (tc->lfo_sync) {
                    int sd = ((int)tc->lfo_rate * (N_LFOSYNC - 1) + 50) / 100;
                    sd = clamp(sd + (e_k[0] > 0 ? 1 : -1), 0, N_LFOSYNC - 1);
                    int32_t nv = (sd * 100 + (N_LFOSYNC - 1) / 2) / (N_LFOSYNC - 1);
                    edit_u8_lockable(last_trk, PL_LFO_RATE, &tc->lfo_rate, nv - (int32_t)tc->lfo_rate, 0, 100);
                } else {
                    edit_u8_lockable(last_trk, PL_LFO_RATE, &tc->lfo_rate, e_k[0] * 2, 0, 100);
                }
            }
            if (e_k[1]) {
                tc->lfo_mode = (uint8_t)clamp((int32_t)tc->lfo_mode + (e_k[1] > 0 ? 1 : -1), 0, N_LMODE - 1);
                voice_lfo_reset((int)last_trk);
                dirty = 1u;
            }
            if (e_k[2]) {
                int32_t nf = clamp((int32_t)tc->lfo_fade + e_k[2] * 2, -100, 100);
                if (nf == 0) voice_lfo_reset((int)last_trk);
                tc->lfo_fade = (int8_t)nf;
                dirty = 1u;
            }
        }
        (void)lfo_st_cur_trk;
    } else if (screen == SCR_TRIG) {
        /* ARP button -> TRIG screen (4x4 step grid, OCT-/OCT+ pages; KS=NOTE, KA=N.LEN, K1..K4=PROB/MICRO/RETRIG/VEL) */
        if (e_sel != 0 && sel_bus < N_TRACKS) {
            dismiss_hot_list();
            if (held_step >= 0) {
                step_t *st = &pat.steps[sel_bus][held_step];
                int32_t cur_n = st->note > 0 ? (int32_t)st->note : (int32_t)tc->base_note;
                ensure_held_step_trig(sel_bus, held_step);
                st->note = (int8_t)clamp(cur_n + e_sel, 12, 108);
                held_step_plocked = 1u;
                dirty = 1u;
            } else {
                tc->base_note = (uint8_t)clamp((int32_t)tc->base_note + e_sel, 12, 108);
                dirty = 1u;
            }
        }
        if (e_alg != 0 && sel_bus < N_TRACKS) {
            dismiss_hot_list();
            edit_u8_lockable(sel_bus, PL_NOTE_LEN, &tc->note_len, e_alg > 0 ? 1 : -1, 0, N_NLEN - 1);
        }
        if (held_step >= 0) {
            step_t *st = &pat.steps[sel_bus][held_step];
            if (e_k[0]) {
                int32_t pos = (int32_t)cond_to_ui_pos(step_get_cond(st));
                pos = clamp(pos + e_k[0], 0, N_COND - 1);
                ensure_held_step_trig(sel_bus, held_step);
                step_set_cond(st, COND_UI_ORDER[pos]);
                held_step_plocked = 1u; dirty = 1u;
            }
            if (e_k[1]) {
                int32_t m = clamp((int32_t)(st->cond_micro >> 4) + e_k[1], 0, 14);
                ensure_held_step_trig(sel_bus, held_step);
                st->cond_micro = (uint8_t)((st->cond_micro & 0x0Fu) | ((uint8_t)m << 4));
                held_step_plocked = 1u; dirty = 1u;
            }
            if (e_k[2]) {
                int32_t rt = clamp((int32_t)((st->flags & SF_RETRIG_MASK) >> SF_RETRIG_SHIFT) + (e_k[2] > 0 ? 1 : -1), 0, 3);
                ensure_held_step_trig(sel_bus, held_step);
                st->flags = (uint8_t)((st->flags & ~SF_RETRIG_MASK) | ((uint8_t)rt << SF_RETRIG_SHIFT));
                held_step_plocked = 1u; dirty = 1u;
            }
            if (e_k[3]) {
                ensure_held_step_trig(sel_bus, held_step);
                st->vel = (uint8_t)clamp((int32_t)st->vel + e_k[3] * 3, 1, 127);
                held_step_plocked = 1u; dirty = 1u;
            }
        }
    } else if (screen == SCR_SEQ) {
        /* SEQ button -> Sequencer screen (EUCLID / STEP):
         * PRESET=Seq Mode, ALGO=Clk Div, SELECT=Length.
         *   EUCLID: K1=Pulses, K2=Rotate, K3=Accent, K4=Prob
         *   STEP  : K1=Length, K2=Tempo,  K3=Swing,  K4=Page */
        if (e_pre != 0 && sel_bus < N_TRACKS) {
            track_cfg_t *st = &pat.trk[sel_bus];
            st->seq_mode = (uint8_t)((st->seq_mode + N_SEQM + (e_pre > 0 ? 1 : -1)) % N_SEQM);
            if (st->seq_mode == SEQM_EUCLID) {
                uint8_t l = st->seq_len > 0u ? st->seq_len : 16u;
                if (st->euc_pulses > l) st->euc_pulses = l;
                if (st->euc_rot >= l) st->euc_rot = (uint8_t)(st->euc_rot % l);
                if (st->euc_accent > st->euc_pulses) st->euc_accent = st->euc_pulses;
            }
            touch_hot_list(HL_SEQ_MODE);
            dirty = 1u;
        }
        if (e_alg != 0 && sel_bus < N_TRACKS) {
            dismiss_hot_list();
            pat.trk[sel_bus].clk_div = (uint8_t)clamp((int32_t)pat.trk[sel_bus].clk_div + (e_alg > 0 ? 1 : -1), 0, N_DIV - 1);
            dirty = 1u;
        }
        {
            int is_euc = (sel_bus < N_TRACKS && pat.trk[sel_bus].seq_mode == SEQM_EUCLID);
            if (e_sel != 0 || (!is_euc && e_k[0] != 0)) {
                int32_t d = e_sel ? e_sel : e_k[0];
                dismiss_hot_list();
                if (sel_bus < N_TRACKS) {
                    track_cfg_t *st = &pat.trk[sel_bus];
                    uint8_t nl = (uint8_t)clamp((int32_t)st->seq_len + d, 1, (int32_t)MAX_STEPS);
                    st->seq_len = nl;
                    if (st->euc_pulses > nl) st->euc_pulses = nl;
                    if (st->euc_rot >= nl) st->euc_rot = (uint8_t)(nl - 1u);
                    if (st->euc_accent > st->euc_pulses) st->euc_accent = st->euc_pulses;
                } else {
                    pat.bus_len[sel_bus - BUS_FX1] = (uint8_t)clamp((int32_t)pat.bus_len[sel_bus - BUS_FX1] + d, 1, (int32_t)MAX_STEPS);
                }
                clamp_step_page();
                dirty = 1u;
            }
            if (is_euc) {
                track_cfg_t *st = &pat.trk[sel_bus];
                uint8_t l = st->seq_len > 0u ? st->seq_len : 16u;
                if (e_k[0]) {
                    st->euc_pulses = (uint8_t)clamp((int32_t)st->euc_pulses + e_k[0], 0, (int32_t)l);
                    if (st->euc_accent > st->euc_pulses) st->euc_accent = st->euc_pulses;
                    dirty = 1u;
                }
                if (e_k[1] && l > 1u) {
                    int32_t nr = ((int32_t)st->euc_rot + e_k[1]) % (int32_t)l;
                    if (nr < 0) nr += (int32_t)l;
                    st->euc_rot = (uint8_t)nr;
                    dirty = 1u;
                }
                if (e_k[2]) {
                    st->euc_accent = (uint8_t)clamp((int32_t)st->euc_accent + e_k[2], 0, (int32_t)st->euc_pulses);
                    dirty = 1u;
                }
                if (e_k[3]) {
                    st->euc_prob = (uint8_t)clamp((int32_t)st->euc_prob + e_k[3] * 2, 0, 100);
                    dirty = 1u;
                }
            } else {
                if (e_k[1]) { glo.tempo_bpm = (uint16_t)clamp((int32_t)glo.tempo_bpm + e_k[1], 20, 300); mark_glo_dirty(); }
                if (e_k[2]) { glo.swing = (uint8_t)clamp((int32_t)glo.swing + e_k[2], 50, 75); mark_glo_dirty(); }
                if (e_k[3]) {
                    uint8_t len = active_lane_len(sel_bus);
                    uint8_t maxp = len > 0u ? (uint8_t)((len - 1u) >> 4) : 0u;
                    step_page = (uint8_t)clamp((int32_t)step_page + (e_k[3] > 0 ? 1 : -1), 0, (int32_t)maxp);
                }
            }
        }
    } else if (screen == SCR_FX) {
        if (sel_bus == BUS_FX2) {
            if (e_pre != 0) { pat.fx.fx2_algo = (uint8_t)((pat.fx.fx2_algo + N_FXB + (e_pre > 0 ? 1 : -1)) % N_FXB); touch_hot_list(HL_FX2); dirty = 1u; }
            if (e_sel != 0) { dismiss_hot_list(); pat.fx.fx2_ret = (uint8_t)clamp((int32_t)pat.fx.fx2_ret + e_sel * 2, 0, 100); dirty = 1u; }
            if (e_alg != 0) { dismiss_hot_list(); pat.fx.fx2_width = (uint8_t)clamp((int32_t)pat.fx.fx2_width + e_alg * 2, 0, 100); dirty = 1u; }
            for (i = 0; i < 4; i++)
                if (e_k[i]) edit_u8_lockable(BUS_FX2, (uint8_t)(PL_FX2_K1 + i), &pat.fx.fx2_k[i], e_k[i] * 2, 0, 100);
        } else if (sel_bus == BUS_MASTER) {
            if (e_pre != 0) { pat.fx.mst_drv_type = (uint8_t)((pat.fx.mst_drv_type + N_MDRV + (e_pre > 0 ? 1 : -1)) % N_MDRV); touch_hot_list(HL_MDRV); dirty = 1u; }
            if (e_sel != 0) { pat.fx.mst_sc_src   = (uint8_t)((pat.fx.mst_sc_src + N_SC + (e_sel > 0 ? 1 : -1)) % N_SC); touch_hot_list(HL_SC); dirty = 1u; }
            if (e_alg != 0) { dismiss_hot_list(); pat.fx.mst_bypass = (uint8_t)(e_alg < 0 ? 1u : 0u); dirty = 1u; }
            if (e_k[0]) edit_u8_lockable(BUS_MASTER, PL_MST_DRIVE,  &pat.fx.mst_drive,  e_k[0] * 2, 0, 100);
            if (e_k[1]) edit_u8_lockable(BUS_MASTER, PL_MST_THRESH, &pat.fx.mst_thresh, e_k[1] * 2, 0, 100);
            if (e_k[2]) edit_u8_lockable(BUS_MASTER, PL_MST_REL,    &pat.fx.mst_rel,    e_k[2] * 2, 0, 100);
            if (e_k[3]) edit_u8_lockable(BUS_MASTER, PL_MST_MIX,    &pat.fx.mst_mix,    e_k[3] * 2, 0, 100);
        } else {
            /* BUS_FX1 (Send A): exact Crescent FX1 algorithms + Page 2 (tap b8 again) */
            if (e_pre != 0) {
                uint8_t na = (uint8_t)((pat.fx.fx1_algo + N_FXA + (e_pre > 0 ? 1 : -1)) % N_FXA);
                pat.fx.fx1_algo = na;
                fx1_page = 0u;
                if (na == FXA_BEADY) {
                    pat.fx.fx1_sub = BEADY_QUAL_COLD;
                    pat.fx.fx1_p2[0] = 50; pat.fx.fx1_p2[1] = 30; pat.fx.fx1_p2[2] = 50; pat.fx.fx1_p2[3] = 0;
                } else if (na == FXA_CLOUDY) {
                    pat.fx.fx1_sub = CLD_SUB_STRETCH;
                    pat.fx.fx1_p2[0] = 50; pat.fx.fx1_p2[1] = 45; pat.fx.fx1_p2[2] = 75; pat.fx.fx1_p2[3] = 0;
                } else if (na == FXA_SAP) {
                    pat.fx.fx1_sub = SAP_SUB_LATEX;
                } else if (na == FXA_TRYAD) {
                    pat.fx.fx1_sub = 0u;
                    pat.fx.fx1_p2[0] = 0u;
                } else if (na == FXA_TAPE_DLY) {
                    pat.fx.fx1_p2[0] = 50; pat.fx.fx1_p2[1] = 75; pat.fx.fx1_p2[2] = 0; pat.fx.fx1_p2[3] = pat.fx.fx1_tone;
                }
                touch_hot_list(HL_FX1);
                dirty = 1u;
            }
            if (e_sel != 0) { dismiss_hot_list(); pat.fx.fx1_ret = (uint8_t)clamp((int32_t)pat.fx.fx1_ret + e_sel * 2, 0, 100); dirty = 1u; }
            if (e_alg != 0) {
                if (pat.fx.fx1_algo == FXA_SAP) {
                    pat.fx.fx1_sub = (uint8_t)((pat.fx.fx1_sub + N_SAP_SUB + (e_alg > 0 ? 1u : (N_SAP_SUB - 1u))) % N_SAP_SUB);
                    touch_hot_list(HL_FX1_SUB);
                } else if (pat.fx.fx1_algo == FXA_CLOUDY) {
                    pat.fx.fx1_sub = (uint8_t)((pat.fx.fx1_sub + N_CLD_SUB + (e_alg > 0 ? 1u : (N_CLD_SUB - 1u))) % N_CLD_SUB);
                    touch_hot_list(HL_FX1_SUB);
                } else if (pat.fx.fx1_algo == FXA_BEADY) {
                    pat.fx.fx1_sub = (uint8_t)((pat.fx.fx1_sub + N_BEADY_QUAL + (e_alg > 0 ? 1u : (N_BEADY_QUAL - 1u))) % N_BEADY_QUAL);
                    touch_hot_list(HL_FX1_SUB);
                } else if (pat.fx.fx1_algo == FXA_TRYAD) {
                    dismiss_hot_list();
                    pat.fx.fx1_sub = (uint8_t)clamp((int32_t)pat.fx.fx1_sub + e_alg * 2, 0, 100);
                } else if (pat.fx.fx1_algo == FXA_TAPE_DLY) {
                    dismiss_hot_list();
                    pat.fx.fx1_tone = (uint8_t)clamp((int32_t)pat.fx.fx1_tone + e_alg * 2, 0, 100);
                    pat.fx.fx1_p2[3] = pat.fx.fx1_tone;
                } else {
                    dismiss_hot_list();
                    pat.fx.fx1_muted ^= 1u;
                }
                dirty = 1u;
            }
            {
                int has_p2 = (pat.fx.fx1_algo == FXA_TAPE_DLY || pat.fx.fx1_algo == FXA_BEADY ||
                              pat.fx.fx1_algo == FXA_CLOUDY || pat.fx.fx1_algo == FXA_TRYAD);
                if (has_p2 && fx1_page == 1u) {
                    for (i = 0; i < 4; i++) {
                        if (!e_k[i]) continue;
                        if (pat.fx.fx1_algo == FXA_TAPE_DLY && i == 3) {
                            pat.fx.fx1_tone = (uint8_t)clamp((int32_t)pat.fx.fx1_tone + e_k[i] * 2, 0, 100);
                            pat.fx.fx1_p2[3] = pat.fx.fx1_tone;
                        } else if ((pat.fx.fx1_algo == FXA_TAPE_DLY && i == 2) ||
                                   ((pat.fx.fx1_algo == FXA_BEADY || pat.fx.fx1_algo == FXA_CLOUDY) && i == 3) ||
                                   (pat.fx.fx1_algo == FXA_TRYAD && i == 0)) {
                            pat.fx.fx1_p2[i] = (e_k[i] > 0) ? 100u : 0u;
                        } else {
                            pat.fx.fx1_p2[i] = (uint8_t)clamp((int32_t)pat.fx.fx1_p2[i] + e_k[i] * 2, 0, 100);
                        }
                        dirty = 1u;
                    }
                } else {
                    for (i = 0; i < 4; i++)
                        if (e_k[i]) edit_u8_lockable(BUS_FX1, (uint8_t)(PL_FX1_K1 + i), &pat.fx.fx1_k[i], e_k[i] * 2, 0, 100);
                }
            }
        }
    }
}

static inline int screen_is_track_only(uint8_t sc)
{
    return sc == SCR_HOME || sc == SCR_EDIT || sc == SCR_ENV ||
           sc == SCR_FLT  || sc == SCR_TFX  || sc == SCR_LFO;
}

static inline uint8_t active_step_lane(void)
{
    return screen_is_track_only(screen) ? last_trk : sel_bus;
}

static void enter_track_screen(uint8_t sc)
{
    screen = sc;
    preset_renaming = 0u;
    preset_confirm = 0u;
    if (sel_bus >= N_TRACKS) {
        sel_bus = last_trk;
        clamp_step_page();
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
    uint8_t prev_scr = screen, prev_bus = sel_bus, prev_tfx_p = tfx_page, prev_fx1_p = fx1_page;

    if (b_rise || k_rise) dismiss_hot_list();
    if (preset_confirm != 0u && (now - preset_confirm_at) >= SAVE_CONFIRM_MS) preset_confirm = 0u;

    /* B_HOME: Go to HOME mixer; when holding a step key in STEP REC, clear all P-locks & step overrides! */
    if (b_rise & (1u << B_HOME)) {
        if (held_step >= 0) {
            uint8_t lane = active_step_lane();
            step_t *st = &pat.steps[lane][(uint8_t)held_step];
            plock_clear_step(&pat, lane, (uint8_t)held_step);
            st->note = 0;
            st->vel = 104u;
            st->cond_micro = (7u << 4) | COND_100;
            st->flags &= (uint8_t)~(SF_PLOCK | SF_RETRIG_MASK | SF_ACCENT | SF_COND_HI_MASK);
            held_step_plocked = 1u;
            dirty = 1u;
            show_toast("LOCK CLR");
        } else if (screen != SCR_HOME) {
            home_prev_screen = screen;
            enter_track_screen(SCR_HOME);
        }
    }
    if (b_rise & (1u << B_EDIT)) {
        if (screen == SCR_EDIT && pat.trk[last_trk].machine == MCH_SAMPLE) {
            track_cfg_t *tc = &pat.trk[last_trk];
            tc->smpl_mode = (uint8_t)((tc->smpl_mode + 1u) % N_SMODE);
            if (tc->smpl_mode != SMODE_PLAY) sample_gran_prepare(&g_sbank, tc->sub);
            {
                char msg[16];
                str_set(msg, "SMPL ");
                str_append(msg, SMODE_NAMES[tc->smpl_mode]);
                show_toast(msg);
            }
            dirty = 1u;
        } else {
            enter_track_screen(SCR_EDIT);
        }
    }
    if (b_rise & (1u << B_ENV))  enter_track_screen(SCR_ENV);
    if (b_rise & (1u << B_SEL))  enter_track_screen(SCR_FLT);
    if (b_rise & (1u << B_LFO))  enter_track_screen(SCR_LFO);
    if (b_rise & (1u << B_SEQ))  { screen = SCR_SEQ;  preset_renaming = 0u; preset_confirm = 0u; }
    if (b_rise & (1u << B_GLO))  { screen = SCR_GLO;  preset_renaming = 0u; preset_confirm = 0u; }
    /* B_FX: Per-Track Insert FX (Crescent BARK); second tap toggles BARK P1 <-> P2 (Ring Mod) */
    if (b_rise & (1u << B_FX))   {
        if (screen == SCR_TFX) { preset_renaming = 0u; preset_confirm = 0u; tfx_page ^= 1u; }
        else { enter_track_screen(SCR_TFX); tfx_page = 0u; }
    }

    /* B_ARP + B_PLAY chord -> toggle Chromatic Keyboard mode from ANY screen (without toggling transport);
     * B_ARP alone (on release) -> open TRIG screen (NOTE/N.LEN/PROB/MICRO/RETRIG/VEL) */
    if (b_rise & (1u << B_ARP)) {
        if (btns & (1u << B_PLAY)) {
            arp_combo = 1u;
            kb_mode ^= 1u;
            if (kb_mode) { step_rec = 0u; held_step = -1; held_step_plocked = 0u; }
            show_toast(kb_mode ? "KB MODE" : "TRACK MODE");
        } else {
            arp_combo = 0u;
        }
    }
    if (b_fall & (1u << B_ARP)) {
        if (!arp_combo) {
            screen = SCR_TRIG;
            preset_renaming = 0u;
            preset_confirm = 0u;
        }
        arp_combo = 0u;
    }

    /* B_ARP + B_PLAY -> Chromatic Keyboard mode (KB MODE);
     * B_REC + B_PLAY -> Live Record (Elektron style);
     * B_PLAY alone   -> Instant Transport Start / Stop */
    if (b_rise & (1u << B_PLAY)) {
        if (btns & (1u << B_ARP)) {
            arp_combo = 1u;
            kb_mode ^= 1u;
            if (kb_mode) { step_rec = 0u; held_step = -1; held_step_plocked = 0u; }
            show_toast(kb_mode ? "KB MODE" : "TRACK MODE");
        } else if (btns & (1u << B_REC)) {
            rec_combo = 1u;
            live_rec ^= 1u;
            if (live_rec) {
                step_rec = 0u;
                white_mute = 0u;
                held_step = -1;
                held_step_plocked = 0u;
                if (!seq_running) ui_ev_push(UIEV_PLAY_START, 0u, 0, 0u);
            }
            show_toast(live_rec ? "LIVE REC" : "LIVE OFF");
        } else if (seq_running) {
            seq_running = 0u;
            seq_fire_now = 0u;
            live_rec = 0u;
            ui_ev_push(UIEV_PLAY_STOP, 0u, 0, 0u);
        } else {
            ui_ev_push(UIEV_PLAY_START, 0u, 0, 0u);
        }
    }

    /* B_REC gestures:
     *   Short tap REC (<350 ms)  : Toggle Elektron Step Sequencer on white keys (never changes screen!)
     *   PLAY + REC (either order): Toggle Live Record (LIVE REC)
     *   Hold REC (>=350 ms)      : FILL trig condition while held (releases without toggling step_rec) */
    if (b_rise & (1u << B_REC)) {
        if (btns & (1u << B_PLAY)) {
            rec_combo = 1u;
            live_rec ^= 1u;
            if (live_rec) {
                step_rec = 0u;
                white_mute = 0u;
                held_step = -1;
                held_step_plocked = 0u;
            }
            show_toast(live_rec ? "LIVE REC" : "LIVE OFF");
        } else {
            rec_hold_t0 = now;
            rec_combo = 0u;
        }
    }
    if (b_fall & (1u << B_REC)) {
        if (!rec_combo && (now - rec_hold_t0) < REC_FILL_HOLD_MS) {
            step_rec ^= 1u;
            if (step_rec) {
                live_rec = 0u;
                kb_mode = 0u;
            } else {
                held_step = -1;
                held_step_plocked = 0u;
            }
            show_toast(step_rec ? "STEP REC" : (white_mute ? "TRACK MUTE" : "TRACK PLAY"));
        }
        rec_combo = 0u;
    }

    /* Exact Crescent SAVE gestures:
     *   HOME + SAVE      : Quick-Restore from flash working state
     *   Short tap SAVE   : Open SAVE (PATTERNS) screen; on SAVE screen, Store / Confirm / Commit Rename
     *   Long press SAVE  : Quick-Save working pattern to flash (450 ms) */
    {
        uint32_t save_bit = 1u << B_SAVE;
        uint32_t home_bit = 1u << B_HOME;
        if (b_rise & save_bit) {
            if (btns & home_bit) {
                screen = home_prev_screen;
                preset_renaming = 0u;
                preset_confirm = 0u;
                ui_ev_push(UIEV_LOAD_FLASH, 0u, 0, 0u);
                show_toast("RESTORED");
                save_long_fired = 1u;
            } else if (screen == SCR_SAVE) {
                preset_screen_save_btn(now);
                save_long_fired = 1u;
            } else {
                save_hold_t0 = now;
                save_long_fired = 0u;
            }
        } else if ((btns & save_bit) && !save_long_fired && (now - save_hold_t0) >= SAVE_HOLD_MS) {
            save_long_fired = 1u;
            (void)save_working_to_flash(0);
        } else if ((b_fall & save_bit) && !save_long_fired) {
            pb_capture_cur();
            if (active_pat_slot >= 1u && active_pat_slot <= PAT_BANK_COUNT)
                preset_cursor = active_pat_slot;
            preset_renaming = 0u;
            preset_confirm = 0u;
            screen = SCR_SAVE;
        }
    }

    /* OCT- / OCT+: shift keyboard octave in KB mode, or step page 1..8 (up to 128 steps) */
    if (b_rise & (1u << B_OCTDN)) {
        if (kb_mode) {
            if (kb_oct > -2) kb_oct--;
        } else {
            if (step_page > 0u) step_page--;
        }
    }
    if (b_rise & (1u << B_OCTUP)) {
        if (kb_mode) {
            if (kb_oct < 3) kb_oct++;
        } else {
            uint8_t lane = active_step_lane();
            uint8_t len = active_lane_len(lane);
            if (step_page < 7u) {
                step_page++;
                uint8_t need = (uint8_t)((step_page + 1u) * 16u);
                if (len < need) {
                    if (lane < N_TRACKS) pat.trk[lane].seq_len = need;
                    else pat.bus_len[lane - BUS_FX1] = need;
                    dirty = 1u;
                }
            }
        }
    }

    /* 27-Key Handling:
     *   1. KB MODE (ARP+PLAY): all 27 keys play last_trk chromatically (supports LIVE REC + legato)
     *   2. NORMAL / STEP REC:
     *      - Black keys (B0..B10): ALWAYS select T1..T8 / FX1 / FX2 / MST silently (never plays!)
     *      - White keys when REC ON  (step_rec=1): 16-step Elektron sequencer + hold-key P-locks
     *      - White keys when REC OFF (step_rec=0): aligned keys T1..T8 (F3,G3,A3,C4,D4,F4,G4,A4)
     *        play tracks (F5 LED ON) or mute T1..T8/FX1/FX2 (F5 LED OFF); F5 (key 24) toggles! */
    for (k = 0; k < NKEYS; k++) {
        if (k_rise & (1u << k)) {
            if (kb_mode) {
                int32_t note = clamp(53 + (int32_t)kb_oct * 12 + (int32_t)k, 12, 108);
                ui_ev_push(UIEV_TRIG, last_trk, (int8_t)note, 117u);
                if (live_rec && seq_running) {
                    uint8_t len = pat.trk[last_trk].seq_len > 0u ? pat.trk[last_trk].seq_len : 16u;
                    uint8_t s = trk_step[last_trk] > 0u ? (uint8_t)(trk_step[last_trk] - 1u) : (uint8_t)(len - 1u);
                    step_put(&pat, last_trk, s, 112, (int8_t)note);
                    dirty = 1u;
                }
                continue;
            }
            int bi = find_black_idx(k);
            if (bi >= 0) {
                int same_bus = (sel_bus == (uint8_t)bi);
                sel_bus = (uint8_t)bi;
                if (bi < N_TRACKS) {
                    last_trk = (uint8_t)bi;
                    if (screen == SCR_FX) screen = SCR_EDIT;
                } else {
                    int has_p2 = (pat.fx.fx1_algo == FXA_TAPE_DLY || pat.fx.fx1_algo == FXA_BEADY ||
                                  pat.fx.fx1_algo == FXA_CLOUDY || pat.fx.fx1_algo == FXA_TRYAD);
                    if (screen == SCR_FX && same_bus && bi == BUS_FX1 && has_p2) {
                        fx1_page ^= 1u;
                    } else {
                        screen = SCR_FX;
                        fx1_page = 0u;
                    }
                }
                clamp_step_page();
                continue;
            }
            if (step_rec) {
                int wi = find_white_idx(k);
                if (wi >= 0) {
                    int sidx = (int)step_page * 16 + wi;
                    if (sidx < (int)MAX_STEPS) {
                        held_step = (int8_t)sidx;
                        held_step_plocked = 0u;
                    }
                }
            } else if (k == MUTE_TOGGLE_KEY) {
                white_mute ^= 1u;
                if (white_mute) live_rec = 0u;
                show_toast(white_mute ? "TRACK MUTE" : "TRACK PLAY");
            } else {
                int twi = find_track_white_idx(k);
                if (twi >= 0) {
                    if (white_mute) {
                        if (twi < N_TRACKS) pat.trk[twi].muted ^= 1u;
                        else if (twi == BUS_FX1) pat.fx.fx1_muted ^= 1u;
                        else if (twi == BUS_FX2) pat.fx.fx2_muted ^= 1u;
                        else if (twi == BUS_MASTER) pat.fx.mst_bypass ^= 1u;
                    } else if (twi < N_TRACKS) {
                        ui_ev_push(UIEV_TRIG, (uint8_t)twi, (int8_t)pat.trk[twi].base_note, 117u);
                        if (live_rec && seq_running) {
                            uint8_t len = pat.trk[twi].seq_len > 0u ? pat.trk[twi].seq_len : 16u;
                            uint8_t s = trk_step[twi] > 0u ? (uint8_t)(trk_step[twi] - 1u) : (uint8_t)(len - 1u);
                            step_put(&pat, (uint8_t)twi, s, 112, 0);
                            dirty = 1u;
                        }
                    }
                }
            }
        }
        if (k_fall & (1u << k)) {
            if (kb_mode) {
                if (keys == 0u) ui_ev_push(UIEV_NOTE_OFF, last_trk, 0, 0u);
                continue;
            }
            if (step_rec) {
                int wi = find_white_idx(k);
                if (wi >= 0) {
                    int sidx = (int)step_page * 16 + wi;
                    if (held_step == sidx) {
                        uint8_t lane = active_step_lane();
                        int is_euc = (lane < N_TRACKS && pat.trk[lane].seq_mode == SEQM_EUCLID);
                        if (!held_step_plocked) {
                            step_t *st = &pat.steps[lane][sidx];
                            if (is_euc) {
                                if (plock_step_has(&pat, lane, (uint8_t)sidx) || st->note != 0 ||
                                    st->cond_micro != ((7u << 4) | COND_100) ||
                                    (st->flags & (SF_RETRIG_MASK | SF_ACCENT | SF_COND_HI_MASK)) != 0u) {
                                    plock_clear_step(&pat, lane, (uint8_t)sidx);
                                    st->note = 0;
                                    st->vel = 104u;
                                    st->cond_micro = (7u << 4) | COND_100;
                                    st->flags &= (uint8_t)~(SF_PLOCK | SF_RETRIG_MASK | SF_ACCENT | SF_COND_HI_MASK);
                                    dirty = 1u;
                                    show_toast("LOCK CLR");
                                }
                            } else if (st->flags & SF_TRIG) {
                                st->flags = 0u;
                                st->note = 0;
                                st->vel = 104u;
                                st->cond_micro = (7u << 4) | COND_100;
                                plock_clear_step(&pat, lane, (uint8_t)sidx);
                                dirty = 1u;
                            } else {
                                plock_clear_step(&pat, lane, (uint8_t)sidx);
                                st->flags = SF_TRIG;
                                st->note = 0;
                                st->vel = 104u;
                                st->cond_micro = (7u << 4) | COND_100;
                                dirty = 1u;
                            }
                        }
                        held_step = -1;
                        held_step_plocked = 0u;
                    }
                }
            } else if (!white_mute) {
                int twi = find_track_white_idx(k);
                if (twi >= 0 && twi < N_TRACKS) {
                    ui_ev_push(UIEV_NOTE_OFF, (uint8_t)twi, 0, 0u);
                }
            }
        }
    }

    if (screen != prev_scr || sel_bus != prev_bus || tfx_page != prev_tfx_p || fx1_page != prev_fx1_p) {
        ui_clear_turned();
    }
    handle_encoders();
    prev_keys = keys;
    prev_btns = btns;
}

static void update_leds(void)
{
    uint32_t b_led = 0u, k_led = 0u;
    uint8_t lane = active_step_lane();
    if (lane >= N_BUS) lane = 0u;
    int i;
    if (screen == SCR_HOME) b_led |= 1u << B_HOME;
    if (screen == SCR_EDIT) b_led |= 1u << B_EDIT;
    if (screen == SCR_ENV)  b_led |= 1u << B_ENV;
    if (screen == SCR_FLT)  b_led |= 1u << B_SEL;
    if (screen == SCR_TFX)  b_led |= 1u << B_FX;
    if (screen == SCR_LFO)  b_led |= 1u << B_LFO;
    if (screen == SCR_SEQ)  b_led |= 1u << B_SEQ;
    if (screen == SCR_TRIG) b_led |= 1u << B_ARP;
    if (screen == SCR_GLO)  b_led |= 1u << B_GLO;
    if (screen == SCR_SAVE) b_led |= 1u << B_SAVE;
    if (seq_running)        b_led |= 1u << B_PLAY;
    if (live_rec) {
        if ((plat_ms() >> 7) & 1u) b_led |= 1u << B_REC;
    } else if (step_rec) {
        b_led |= 1u << B_REC;
    }
    if (kb_mode) {
        b_led |= (1u << B_OCTDN) | (1u << B_OCTUP);
    }

    if (kb_mode) {
        /* Chromatic Keyboard mode: C4/C5 octave markers + active pressed keys */
        k_led = prev_keys ^ ((1u << 7) | (1u << 19));
    } else {
        /* Black keys: ALWAYS show currently selected track/bus */
        if (lane < N_BUS) k_led |= 1u << BLACK_KEYS[lane];

        if (step_rec) {
            /* REC ON: 16 white keys show active steps on current page + running playhead */
            uint8_t cur_s = trk_step[lane];
            uint8_t cur_prev = cur_s > 0u ? (uint8_t)(cur_s - 1u) : (uint8_t)(active_lane_len(lane) - 1u);
            for (i = 0; i < 16; i++) {
                int sidx = (int)step_page * 16 + i;
                int on = lane_step_is_trig(&pat, lane, (uint8_t)sidx);
                if (seq_running && sidx == (int)cur_prev) on = !on;
                if (on) k_led |= 1u << WHITE_KEYS[i];
            }
        } else if (!white_mute) {
            /* REC OFF, PLAY mode: last white key G5 (key 26) ON; T1..T8 white pads light on play/hit */
            k_led |= 1u << MUTE_TOGGLE_KEY;
            for (i = 0; i < N_TRACKS; i++) {
                uint32_t bit = 1u << TRACK_WHITE_KEYS[i];
                if ((prev_keys & bit) || (!pat.trk[i].muted && g_vviz.peak[i] > 0.10f)) {
                    k_led |= bit;
                }
            }
        } else {
            /* REC OFF, MUTE mode: last white key G5 (key 26) OFF; aligned white keys ON = unmuted, OFF = muted */
            for (i = 0; i < N_TRACKS; i++) {
                if (!pat.trk[i].muted) k_led |= 1u << TRACK_WHITE_KEYS[i];
            }
            if (!pat.fx.fx1_muted)  k_led |= 1u << TRACK_WHITE_KEYS[BUS_FX1];
            if (!pat.fx.fx2_muted)  k_led |= 1u << TRACK_WHITE_KEYS[BUS_FX2];
            if (!pat.fx.mst_bypass) k_led |= 1u << TRACK_WHITE_KEYS[BUS_MASTER];
        }
    }
    plat_leds(b_led, k_led);
}

/* ---------------------------------------------------------- Minimal Crescent/Flare UI --- */
static void outline(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    cv_line(x, y, x + w - 1, y, c);
    cv_line(x, y + h - 1, x + w - 1, y + h - 1, c);
    cv_line(x, y, x, y + h - 1, c);
    cv_line(x + w - 1, y, x + w - 1, y + h - 1, c);
}

typedef struct {
    uint8_t  set;
    uint8_t  bipolar;
    uint16_t col;
    float    v;          /* 0..1 unipolar, or -1..+1 bipolar */
    char     label[16];
    char     val[20];
} lui_ctl_t;

typedef struct {
    char      badge[10];
    char      title[24];
    char      right[16];
    uint16_t  right_col;
    lui_ctl_t k[4];
    lui_ctl_t sel;
    lui_ctl_t alg;
} large_ui_cap_t;

static large_ui_cap_t *lui_cap = 0;

static void draw_header(const char *badge, const char *title, const char *right_txt, uint16_t right_col)
{
    if (lui_cap) {
        str_copy(lui_cap->badge, badge, (int)sizeof(lui_cap->badge));
        str_copy(lui_cap->title, title, (int)sizeof(lui_cap->title));
        str_copy(lui_cap->right, right_txt, (int)sizeof(lui_cap->right));
        lui_cap->right_col = right_col;
        return;
    }
    int32_t bw = text_w(&FONT_B, badge) + 10;
    cv_rect(6, 5, bw, 18, FL_ORANGE);
    cv_text(11, 6, &FONT_B, badge, C_BLACK);
    cv_text(12 + bw, 6, &FONT_B, title, FL_ORANGE);
    if (right_txt && right_txt[0]) {
        int32_t rw = text_w(&FONT_XS, right_txt);
        cv_text(234 - rw, 8, &FONT_XS, right_txt, right_col);
    }
}

/* ---------------- Verbatim Crescent AA primitives & K1 SDF anti-aliased knobs ---------------- */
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

static int32_t cv_aa_xmin = 62; /* 62 clips right-viewport visuals cleanly; 0 for full-screen SDF dials */

static APP_MINSIZE __attribute__((noinline)) void cv_blend_ex(int32_t x, int32_t y, uint16_t c, uint32_t a16,
                                                              int max_mode, int32_t cy0, int32_t cy1)
{
    cv_px_t *p;
    uint32_t sr, sg, sb, bg, br, bgg, bb, nr, ng, nb;
    if (lui_cap || !a16) return;
    y += cv_oy;
    if (x < cv_aa_xmin || (uint32_t)x >= cv_w || y < cy0 || y >= cy1) return;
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

/* Uniform 4-column knob geometry aligned vertically with left-side SELECT (top) / ALGO (bottom) above K1! */
#define KNOB_COL(i) (30 + (i) * 60) /* K1=30, K2=90, K3=150, K4=210 */
#define KNOB_Y      188
#define KNOB_RAD    14
#define SIDE_X      30
#define SIDE_KS_Y   44
#define SIDE_KA_Y   112
#define SIDE_RAD    12

#define DIAL_START_DEG 210.0f
#define DIAL_SWEEP_DEG 300.0f

static APP_MINSIZE __attribute__((noinline)) void dial_ex_col(int32_t cx, int32_t cy, int32_t r, float val,
                                                              int bipolar, uint16_t arc_col, uint16_t hand_col)
{
    float v = fm_clampf(val, bipolar ? -1.0f : 0.0f, 1.0f);
    float base_deg = bipolar ? (DIAL_START_DEG + DIAL_SWEEP_DEG * 0.5f) : DIAL_START_DEG;
    float cur_deg = base_deg + (bipolar ? DIAL_SWEEP_DEG * 0.5f : DIAL_SWEEP_DEG) * v;
    float a_min = cur_deg < base_deg ? cur_deg : base_deg;
    float a_max = cur_deg > base_deg ? cur_deg : base_deg;
    float span = a_max - a_min;
    int active = (!bipolar ? (v > 0.004f) : (fm_fabsf(v) > 0.005f)) && span > 0.4f;
    float am_rad = (0.5f * (a_min + a_max)) * (FM_PI / 180.0f);
    float h_rad  = (0.5f * span) * (FM_PI / 180.0f);
    float umx = fm_sinf(am_rad), umy = -fm_cosf(am_rad);
    float cos_h = fm_cosf(h_rad), sin_h = fm_sinf(h_rad);
    float inv_sin_h = 1.0f / (sin_h > 0.04f ? sin_h : 0.04f);
    float fr = (float)r;
    float r_in2 = (fr - 2.7f) * (fr - 2.7f), r_out2 = (fr + 2.7f) * (fr + 2.7f);
    int32_t pad = r + 3, dx, dy;
    uint16_t track_col = RGB(58, 56, 52);
    int32_t prev_xmin = cv_aa_xmin;
    cv_aa_xmin = 0;

    for (dy = -pad; dy <= pad; dy++) {
        int32_t dy2 = dy * dy;
        for (dx = -pad; dx <= pad; dx++) {
            float d2 = (float)(dx * dx + dy2);
            float dist, d_rad, tr_cov;
            if (d2 < r_in2 || d2 > r_out2) continue;
            dist = fm_sqrtf(d2);
            d_rad = fm_fabsf(dist - fr);
            {
                float t_ang = fm_clampf(0.5f + (-(float)dy / dist + 0.8660254f) * (dist * 2.0f), 0.0f, 1.0f);
                tr_cov = fm_clampf(1.35f - d_rad, 0.0f, 1.0f) * t_ang;
                if (tr_cov > 0.0f) cv_blend_ex(cx + dx, cy + dy, track_col, aa_cov16(tr_cov), 0, cv_y0, cv_y1);
            }
            if (active) {
                float a_rad = fm_clampf(1.65f - d_rad, 0.0f, 1.0f);
                if (a_rad > 0.0f) {
                    float c_arc = ((float)dx * umx + (float)dy * umy) / dist;
                    float a_ang = fm_clampf(0.5f + (c_arc - cos_h) * (dist * inv_sin_h), 0.0f, 1.0f);
                    float ac = a_rad * a_ang;
                    if (ac > 0.0f) cv_blend_ex(cx + dx, cy + dy, arc_col, aa_cov16(ac), 0, cv_y0, cv_y1);
                }
            }
        }
    }
    if (bipolar) cv_line_aa_clip((float)cx, (float)(cy - r) - 2.2f, (float)cx, (float)(cy - r) + 1.8f, C_GRAY, 0, cv_y0, cv_y1);
    {
        float rad = cur_deg * (FM_PI / 180.0f);
        float sn = fm_sinf(rad), cs = fm_cosf(rad);
        cv_line_aa_clip((float)cx, (float)cy, (float)cx + sn * (fr - 1.2f), (float)cy - cs * (fr - 1.2f), hand_col, 0, cv_y0, cv_y1);
        cv_dot_aa_clip((float)cx, (float)cy, 2.1f, hand_col, cv_y0, cv_y1);
        cv_dot_aa_clip((float)cx, (float)cy, 0.9f, arc_col, cv_y0, cv_y1);
    }
    cv_aa_xmin = prev_xmin;
}

static void draw_dial(int32_t cx, int32_t cy, int32_t r, float v01, int bipolar,
                      const char *label, const char *valtxt, uint16_t arc_col)
{
    if (v01 < 0.0f) v01 = 0.0f;
    if (v01 > 1.0f) v01 = 1.0f;
    if (lui_cap) {
        lui_ctl_t *p = 0;
        if (cy == KNOB_Y) {
            int32_t col = (cx - 30 + 30) / 60;
            if (col < 0) col = 0;
            else if (col > 3) col = 3;
            p = &lui_cap->k[col];
        } else if (cx == SIDE_X && cy == SIDE_KS_Y) {
            p = &lui_cap->sel;
        } else if (cx == SIDE_X && cy == SIDE_KA_Y) {
            p = &lui_cap->alg;
        }
        if (p) {
            p->set = 1u;
            p->bipolar = (uint8_t)(bipolar != 0);
            p->col = arc_col;
            p->v = bipolar ? (v01 * 2.0f - 1.0f) : v01;
            str_copy(p->label, label, (int)sizeof(p->label));
            str_copy(p->val, valtxt, (int)sizeof(p->val));
        }
        return;
    }
    dial_ex_col(cx, cy, r, bipolar ? (v01 * 2.0f - 1.0f) : v01, bipolar, arc_col, FL_WHITE);
    if (label) {
        int32_t lw = text_w(&FONT_XS, label);
        int32_t lx = cx - lw / 2;
        if (lx < 2) lx = 2;
        else if (lx + lw > 238) lx = 238 - lw;
        cv_text(lx, cy + r + 6, &FONT_XS, label, FL_GRAY);
    }
    if (valtxt) {
        int32_t vw = text_w(&FONT_XS, valtxt);
        int32_t vx = cx - vw / 2;
        if (vx < 2) vx = 2;
        else if (vx + vw > 238) vx = 238 - vw;
        cv_text(vx, cy + r + 18, &FONT_XS, valtxt, FL_WHITE);
    }
}

/* ---------------- Verbatim Crescent Parameter Unit Formatters ---------------- */
static void fmt_time_fl(char *t, float sec)
{
    if (sec < 0.0f) sec = 0.0f;
    if (sec < 0.995f) {
        itoa_dec((int32_t)(sec * 1000.0f + 0.5f), t);
        str_append(t, "ms");
        return;
    }
    int32_t d = (int32_t)(sec * 10.0f + 0.5f);
    char f[4];
    itoa_dec(d / 10, t); str_append(t, ".");
    itoa_dec(d % 10, f); str_append(t, f); str_append(t, "s");
}

static void fmt_dec1_fl(char *out, float v, const char *sfx)
{
    int32_t neg = v < 0.0f;
    float av = neg ? -v : v;
    int32_t d10 = (int32_t)fm_floorf(av * 10.0f + 0.5f);
    char f[4];
    out[0] = 0;
    if (neg && d10 > 0) str_append(out, "-");
    itoa_dec(d10 / 10, out + (neg && d10 > 0 ? 1 : 0));
    str_append(out, ".");
    f[0] = (char)('0' + (d10 % 10));
    f[1] = 0;
    str_append(out, f);
    if (sfx) str_append(out, sfx);
}

static void fmt_hz_short_fl(char *t, float hz)
{
    if (hz < 995.0f) {
        itoa_dec((int32_t)(hz + 0.5f), t);
        str_append(t, "Hz");
        return;
    }
    int32_t d = (int32_t)(hz * 0.01f + 0.5f);
    char f[4];
    itoa_dec(d / 10, t); str_append(t, ".");
    itoa_dec(d % 10, f); str_append(t, f); str_append(t, "k");
}

static void fmt_hz_dec1_fl(char *out, float hz)
{
    if (hz < 9.95f) fmt_dec1_fl(out, hz, "Hz");
    else fmt_hz_short_fl(out, hz);
}

static void fmt_filter_hz_fl(char *t, int is_hp, float fc)
{
    char hz[12];
    t[0] = is_hp ? 'H' : 'L'; t[1] = 'P'; t[2] = ' '; t[3] = 0;
    if (fc < 995.0f) {
        itoa_dec((int32_t)(fc + 0.5f), hz);
    } else {
        int32_t d = (int32_t)(fc * 0.01f + 0.5f);
        char f[4];
        itoa_dec(d / 10, hz); str_append(hz, ".");
        itoa_dec(d % 10, f); str_append(hz, f); str_append(hz, "k");
    }
    str_append(t, hz);
}

static void fmt_st_ex_fl(char *t, float st, const char *zero_str, const char *uc, const char *ust)
{
    int32_t cents = (int32_t)(st * 100.0f + (st >= 0.0f ? 0.5f : -0.5f));
    if (cents == 0 && zero_str) { str_set(t, zero_str); return; }
    if (cents > -100 && cents < 100) {
        fmt_signed(cents, uc, t);
        return;
    }
    {
        int32_t s = (int32_t)(st >= 0.0f ? st + 0.5f : st - 0.5f);
        fmt_signed(s, ust, t);
    }
}

static void fmt_fx_width_fl(char *t, int is_rev, float w)
{
    if (w <= 0.02f) { str_set(t, "MONO"); return; }
    if (w >= 0.96f) { str_set(t, "WIDE"); return; }
    if (is_rev) {
        if (w >= 0.46f && w <= 0.54f) { str_set(t, "STEREO"); return; }
        itoa_dec((int32_t)(w * 200.0f + 0.5f), t);
    } else {
        itoa_dec((int32_t)(w * 100.0f + 0.5f), t);
    }
    str_append(t, "%");
}

static void fmt_tape_tone_fl(char *t, float tone)
{
    if (tone < 0.45f) fmt_filter_hz_fl(t, 0, 310.0f * fm_exp2f((tone / 0.45f) * 2.2f));
    else if (tone > 0.55f) fmt_filter_hz_fl(t, 1, 90.0f * fm_exp2f(((tone - 0.55f) / 0.45f) * 4.55f));
    else str_set(t, "WARM");
}

static float fl_bark_tone_hz(float tone, int *is_hp)
{
    if (tone < 0.45f) {
        if (is_hp) *is_hp = 0;
        return 420.0f * fm_exp2f((tone / 0.45f) * 5.4f);
    }
    if (tone > 0.55f) {
        if (is_hp) *is_hp = 1;
        return 30.0f * fm_exp2f(((tone - 0.55f) / 0.45f) * 6.5f);
    }
    if (is_hp) *is_hp = 0;
    return 0.0f;
}

static float fl_plaits_va_detune_st(float k)
{
    static const float IV[5] = { 0.0f, 7.01f, 12.01f, 19.01f, 24.01f };
    float d = fm_clampf(2.05f * k - 1.025f, -1.0f, 1.0f);
    float s = d < 0.0f ? -1.0f : 1.0f;
    float x = d * s * 3.9999f;
    int ix = (int)x;
    float f = x - (float)ix;
    f = f * f * (3.0f - 2.0f * f);
    f = f * f * (3.0f - 2.0f * f);
    return (IV[ix] + (IV[ix + 1] - IV[ix]) * f) * s;
}

static void fmt_density_fl(char *t, float k2)
{
    float hz = fx_density_hz(k2);
    if (hz <= 0.0f) { str_set(t, "NOTE"); return; }
    if (hz < 10.0f) {
        int32_t d = (int32_t)(hz * 10.0f + 0.5f);
        char f[4];
        itoa_dec(d / 10, t); str_append(t, ".");
        itoa_dec(d % 10, f); str_append(t, f);
    } else {
        itoa_dec((int32_t)(hz + 0.5f), t);
    }
    str_append(t, k2 > 0.5f ? "Hz RND" : "Hz REG");
}

static void fmt_cloudy_tex_fl(char *t, float tex)
{
    if (tex > 0.75f) {
        itoa_dec((int32_t)((tex - 0.75f) * 400.0f + 0.5f), t);
        str_append(t, "% DIFF");
    } else if (tex < 0.35f) {
        str_set(t, "LP ");
        fmt_u_suf((int32_t)(tex / 0.375f * 100.0f + 0.5f), "%", t + 3);
    } else if (tex > 0.42f) {
        str_set(t, "HP ");
        fmt_u_suf((int32_t)((tex - 0.375f) / 0.375f * 100.0f + 0.5f), "%", t + 3);
    } else {
        str_set(t, "FLAT");
    }
}

static void fmt_deja_vu_fl(char *t, float dv)
{
    dv = fm_clampf(dv, 0.0f, 1.0f);
    if (marbles_is_locked(dv)) { str_set(t, "LOCK"); return; }
    if (dv < 0.01f) { str_set(t, "FREE"); return; }
    if (dv >= 0.99f) { str_set(t, "SHUFFLE"); return; }
    {
        int is_mut = (dv < MARBLES_LOCK_LO);
        float u = is_mut ? (MARBLES_LOCK_LO - dv) / MARBLES_LOCK_LO
                         : (dv - MARBLES_LOCK_HI) / (1.0f - MARBLES_LOCK_HI);
        int32_t pct = (int32_t)(u * u * 100.0f + 0.5f);
        if (pct < 1) pct = 1; else if (pct > 99) pct = 99;
        str_set(t, is_mut ? "MUT " : "SHF ");
        itoa_dec(pct, t + 4);
        str_append(t, "%");
    }
}

/* Highlight dial with live Solar Yellow LFO target dot when track's (or any track's bus) LFO modulates `ld`! */
static void draw_dial_lfo(int32_t cx, int32_t cy, int32_t r, float v01, int bipolar,
                          const char *label, const char *valtxt, uint16_t arc_col, uint8_t ld)
{
    draw_dial(cx, cy, r, v01, bipolar, label, valtxt, arc_col);
    if (lui_cap || ld == LD_NONE) return;
    int hit = 0;
    float mv = 0.0f;
    if (ldest_is_bus(ld)) {
        int t;
        for (t = 0; t < N_TRACKS; t++) {
            if (pat.trk[t].lfo_dest == ld) { hit = 1; mv += g_vviz.lfo_val[t] * 0.5f; }
        }
    } else if (pat.trk[last_trk].lfo_dest == ld) {
        hit = 1;
        mv = g_vviz.lfo_val[last_trk] * 0.5f;
    }
    if (hit) {
        float m = v01 + mv;
        int32_t prev_xmin = cv_aa_xmin;
        if (m < 0.0f) m = 0.0f; else if (m > 1.0f) m = 1.0f;
        float rad = (DIAL_START_DEG + m * DIAL_SWEEP_DEG) * (FM_PI / 180.0f);
        cv_aa_xmin = 0;
        cv_dot_aa_clip((float)cx + fm_sinf(rad) * (float)r,
                       (float)cy - fm_cosf(rad) * (float)r, 2.1f, FL_YELLOW, cv_y0, cv_y1);
        cv_aa_xmin = prev_xmin;
    }
}

/* Always-visible left-side KS (SELECT, top) and KA (ALGO, bottom) stack directly above K1! */
static void draw_side_knobs(const char *ka_lbl, const char *ka_val, float ka_v01, int ka_bip, uint16_t ka_col, uint8_t ka_ld,
                            const char *ks_lbl, const char *ks_val, float ks_v01, int ks_bip, uint16_t ks_col, uint8_t ks_ld)
{
    if (!lui_cap) cv_line(60, 28, 60, 164, C_LINE);
    draw_dial_lfo(SIDE_X, SIDE_KS_Y, SIDE_RAD, ks_v01, ks_bip, ks_lbl, ks_val, ks_col, ks_ld);
    draw_dial_lfo(SIDE_X, SIDE_KA_Y, SIDE_RAD, ka_v01, ka_bip, ka_lbl, ka_val, ka_col, ka_ld);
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

/* ---------------- Verbatim Crescent visual headers (Flare palette) ---------------- */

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

/* SAP_LATEX..SAP_BURL defined in state.h */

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
    char badge[8], vka[10], vks[10], v0[10], v1[10], v2[10], v3[10];
    int i;
    if (active_pat_slot == 0u) {
        str_set(badge, "P00");
    } else {
        badge[0] = 'P';
        badge[1] = (char)('0' + (active_pat_slot / 10u));
        badge[2] = (char)('0' + (active_pat_slot % 10u));
        badge[3] = 0;
    }
    const char *mtxt = live_rec ? "LIVE" : (kb_mode ? "KB" : (step_rec ? "STEP" : (white_mute ? "MUTE" : "PLAY")));
    uint16_t mc = (live_rec || kb_mode || white_mute) ? FL_YELLOW : (step_rec ? FL_ORANGE : FL_GRAY);
    draw_header(badge, pat.name, mtxt, mc);

    /* Always-visible left KA / KS stack above K1 */
    itoa_dec((int32_t)glo.tempo_bpm, vka);
    fmt_u_suf(glo.swing, "%", vks);
    draw_side_knobs("TEMPO", vka, (float)(glo.tempo_bpm - 20) / 280.0f, 0, FL_ORANGE, LD_NONE,
                    "SWING", vks, (float)(glo.swing - 50) / 25.0f, 0, FL_ORANGE, LD_NONE);

    /* 8 minimal vertical level & peak bars cleanly shrunk to x=66..234 */
    for (i = 0; i < N_TRACKS; i++) {
        int32_t x = 66 + i * 21;
        int is_sel = (i == (int)last_trk);
        int is_m = pat.trk[i].muted != 0u;
        cv_rect(x + 8, 36, 2, 98, C_LINE);
        if (!is_m) {
            int32_t bh = (int32_t)pat.trk[i].level * 98 / 100;
            int32_t ph = (int32_t)(g_vviz.peak[i] * 98.0f);
            if (ph > 98) ph = 98;
            if (bh > 0) cv_rect(x + 2, 134 - bh, 14, bh, FL_ORANGE_DIM);
            if (ph > 0) cv_rect(x + 4, 134 - ph, 10, ph, is_sel ? FL_YELLOW : FL_WHITE);
        } else {
            cv_line(x + 3, 85, x + 15, 85, C_DIM);
        }
        const char *sn = MCH_SHORT[pat.trk[i].machine];
        int32_t sw = text_w(&FONT_T, sn);
        if (is_sel) {
            cv_rect(x, 142, 18, 13, FL_ORANGE);
            cv_text(x + (18 - sw) / 2, 143, &FONT_T, sn, C_BLACK);
        } else {
            cv_text(x + (18 - sw) / 2, 143, &FONT_T, sn, is_m ? C_DIM : C_GRAY);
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
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)lv * 0.01f, 0, "LEVEL",  v0, knob_col_for(last_trk, PL_LEVEL), LD_MIX_LVL);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)(pn + 50) * 0.01f, 1, "PAN", v1, knob_col_for(last_trk, PL_PAN), LD_MIX_PAN);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)sa * 0.01f, 0, "SEND A", v2, knob_col_for(last_trk, PL_SEND_A), LD_MIX_SA);
        draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD, (float)sb * 0.01f, 0, "SEND B", v3, knob_col_for(last_trk, PL_SEND_B), LD_MIX_SB);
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

/* Exact Crescent continuous label helpers (RAINS BODY, DRYAD/TRYAD MORPH & RATIO, RINGY/SAP K labels) */
static const char *rains_body_label(float b01)
{
    static const char *const BN[5] = { "ICE", "METAL", "CRYSTAL", "GLASS", "WOOD" };
    static const char *const BM[4] = { "ICE-MET", "MET-CRY", "CRY-GLA", "GLA-WOO" };
    float bf = fm_clampf(b01, 0.0f, 1.0f) * 4.0f;
    int bi = (int)bf;
    float f;
    if (bi >= 4) return BN[4];
    f = bf - (float)bi;
    if (f <= 0.16f) return BN[bi];
    if (f >= 0.84f) return BN[bi + 1];
    return BM[bi];
}

static const char *dryad_morph_label(float m01)
{
    static const char *const DN[15] = {
        "WOOD", "WOO-SKI", "SKIN", "SKI-MET", "METAL",
        "MET-REE", "REED", "REE-TWN", "TWIN-T", "WOO-TWN",
        "WOO-MET", "TWN-MET", "TWN-SKI", "REE-SKI", "REE-WOO"
    };
    int idx = (int)(fm_clampf(m01, 0.0f, 1.0f) * 14.0f + 0.5f);
    if (idx < 0) idx = 0; else if (idx > 14) idx = 14;
    return DN[idx];
}

static const char *tryad_morph_label(float m01)
{
    static const char *const TN[17] = {
        "WOOD", "W-S-W", "W-S-M", "S-S-M", "SKIN",
        "S-M-S", "S-M-R", "M-M-R", "METAL", "M-R-M",
        "M-R-T", "R-R-T", "REED", "T-R-R", "T-W-R", "T-W-T", "TWIN-T"
    };
    int idx = (int)(fm_clampf(m01, 0.0f, 1.0f) * 16.0f + 0.5f);
    if (idx < 0) idx = 0; else if (idx > 16) idx = 16;
    return TN[idx];
}

static const char *tryad_ratio_label(float r01)
{
    static const char *const TRN[11] = {
        "SUB5", "UNISN", "MINOR", "SUS4", "LYDN", "5THS", "JUST7", "DARK9", "XENO", "BELL", "2OCT"
    };
    int idx = (int)(fm_clampf(r01, 0.0f, 1.0f) * 10.0f + 0.5f);
    if (idx < 0) idx = 0; else if (idx > 10) idx = 10;
    return TRN[idx];
}

static const char *dryad_couple_label(float c01)
{
    static const char *const DC_N[5] = { "SOLO", "BLOOM", "SURGE", "CLASH", "HOWL" };
    float v = fm_clampf(c01, 0.0f, 1.0f);
    if (v < 0.04f) return DC_N[0];
    if (v < 0.38f) return DC_N[1];
    if (v < 0.63f) return DC_N[2];
    if (v < 0.88f) return DC_N[3];
    return DC_N[4];
}

static const char *tryad_couple_label(float c01)
{
    static const char *const TC_N[6] = { "SOLO", "BLOOM", "SWIRL", "TWIST", "CLASH", "STORM" };
    float v = fm_clampf(c01, 0.0f, 1.0f);
    if (v < 0.04f) return TC_N[0];
    if (v < 0.30f) return TC_N[1];
    if (v < 0.50f) return TC_N[2];
    if (v < 0.70f) return TC_N[3];
    if (v < 0.90f) return TC_N[4];
    return TC_N[5];
}

static const char *dryad_drive_label(float d01)
{
    static const char *const DD_N[5] = { "CLEAN", "GLOW", "GRIT", "FOLD", "BURN" };
    float v = fm_clampf(d01, 0.0f, 1.0f);
    if (v < 0.04f) return DD_N[0];
    if (v < 0.38f) return DD_N[1];
    if (v < 0.63f) return DD_N[2];
    if (v < 0.88f) return DD_N[3];
    return DD_N[4];
}

static const char *tryad_drive_label(float d01)
{
    static const char *const TD_N[5] = { "CLEAN", "SPARK", "BITE", "SNARL", "BLAZE" };
    float v = fm_clampf(d01, 0.0f, 1.0f);
    if (v < 0.04f) return TD_N[0];
    if (v < 0.38f) return TD_N[1];
    if (v < 0.63f) return TD_N[2];
    if (v < 0.88f) return TD_N[3];
    return TD_N[4];
}

static const char *dryad_filter_label(float f01)
{
    static const char *const DF_N[5] = { "DEEP", "WARM", "OPEN", "CRISP", "GLASS" };
    float v = fm_clampf(f01, 0.0f, 1.0f);
    if (v < 0.17f) return DF_N[0];
    if (v < 0.42f) return DF_N[1];
    if (v <= 0.58f) return DF_N[2];
    if (v < 0.83f) return DF_N[3];
    return DF_N[4];
}

static const char *tryad_filter_label(float f01)
{
    static const char *const TF_N[5] = { "DEEP", "PRISM", "OPEN", "GLEAM", "GLASS" };
    int idx = (int)(fm_clampf(f01, 0.0f, 1.0f) * 4.0f + 0.5f);
    if (idx < 0) idx = 0; else if (idx > 4) idx = 4;
    return TF_N[idx];
}

static void fmt_ratio_x(char *t, float r)
{
    int32_t c = (int32_t)(r * 100.0f + 0.5f);
    if (c < 0) c = 0;
    int32_t w = c / 100, d = c % 100;
    itoa_dec(w, t);
    char *p = t;
    while (*p) p++;
    *p++ = '.';
    *p++ = (char)('0' + (d / 10));
    *p++ = (char)('0' + (d % 10));
    *p++ = 'x';
    *p = 0;
}

static const char *ringy_k_label(uint8_t rm, int i)
{
    if (rm == RINGS_MODEL_FM) return i == 0 ? "RATIO" : (i == 3 ? "FDBK" : MCH_K_LABELS[MCH_RINGY][i]);
    if (rm == RINGS_MODEL_SYMPATHETIC && i == 0) return "CHORD";
    return MCH_K_LABELS[MCH_RINGY][i];
}

static const char *sap_k_label(uint8_t sub_alpha, int i)
{
    /* Exact Crescent SAP_K_LABELS indexed alphabetically: BURL, CONE, LATEX, SLICE, WOUND */
    static const char *const SL[N_SAP_SUB][4] = {
        { "SPIN",   "VORTEX",  "MORPH",  "WHIP"   }, /* BURL  */
        { "FREQ",   "INDEX",   "BIAS",   "WAVE"   }, /* CONE  */
        { "CENTER", "SELF-PM", "X-FM",   "DAMP"   }, /* LATEX */
        { "CHAOS",  "DRIFT",   "STARVE", "SPUTTR" }, /* SLICE */
        { "CENTER", "GHOST",   "RESO",   "RATE"   }, /* WOUND */
    };
    return SL[sub_alpha % N_SAP_SUB][i & 3];
}

enum {
    KF_PCT = 0, KF_BPCT, KF_RATIO, KF_HZ, KF_INT, KF_ENUM,
    KF_VA_W, KF_VA_DET, KF_ST24, KF_ST48, KF_CHORD_V, KF_NOISE_Q,
    KF_PART_F, KF_STR_FLT, KF_CHIP_ARP, KF_SWARM_SH
};

static APP_MINSIZE void sel_pfx_int_fl(char *t, const char *pfx, int32_t n, const char *sfx)
{
    char nb[12];
    t[0] = 0;
    if (pfx) str_append(t, pfx);
    itoa_dec(n, nb);
    str_append(t, nb);
    if (sfx) str_append(t, sfx);
}

/* Exact Crescent Plaity Speech bank & word mapping (mirroring speech_engine.cc & lpc_speech_synth_controller.h) */
static int speech_bank_from_h_fl(float h)
{
    float g = fm_clampf(h, 0.0f, 1.0f) * 6.0f;
    if (g <= 2.0f) return g < 0.5f ? -3 : (g < 1.5f ? -2 : -1);
    return (int)clampi((int32_t)((g - 2.0f) * 1.65f), 0, 5) - 1;
}

static const char *speech_bank_name_fl(int bank)
{
    static const char *const B[8] = { "FORMNT", "SAM", "LPC", "COLOR", "NUM", "ABC", "NATO", "SYNTH" };
    return B[clampi(bank + 3, 0, 7)];
}

static APP_MINSIZE void speech_word_info_fl(int bank, float m, char *out, int *wi_out, int *nw_out)
{
    static const uint8_t NW[5] = { 7, 11, 26, 26, 22 };
    static const char *const W[4] = {
        "RED\0ORANGE\0YELLOW\0GREEN\0BLUE\0INDIGO\0VIOLET",
        "ZERO\0ONE\0TWO\0THREE\0FOUR\0FIVE\0SIX\0SEVEN\0EIGHT\0NINE\0TEN",
        "ALPHA\0BRAVO\0CHARLIE\0DELTA\0ECHO\0FOXTROT\0GOLF\0HOTEL\0INDIA\0JULIET\0KILO\0LIMA\0MIKE\0"
        "NOVEMBER\0OSCAR\0PAPA\0QUEBEC\0ROMEO\0SIERRA\0TANGO\0UNIFORM\0VICTOR\0WHISKEY\0XRAY\0YANKEE\0ZULU",
        "ANALOG\0CIRCUIT\0CLOCK\0CONTROL\0DIGITAL\0ELECTRONIC\0FILTER\0FREQUENCY\0GENERATOR\0INSTRUMENT\0"
        "KNOB\0MACHINE\0MODULAR\0MODULATOR\0OPERATOR\0OSCILLATOR\0PATCH\0SEQUENCER\0SYNTHESIZER\0VCA\0VOLTAGE\0WAVEFORM"
    };
    if (bank < 0 || bank >= 5) {
        if (wi_out) *wi_out = 0;
        if (nw_out) *nw_out = 0;
        if (out) str_set(out, bank == -3 ? "FORMANT" : (bank == -2 ? "SAM" : "LPC PHONEME"));
        return;
    }
    {
        int nw = NW[bank];
        int wi = (int)clampi((int32_t)(fm_clampf(m, 0.0f, 1.0f) * (float)nw), 0, nw - 1);
        if (wi_out) *wi_out = wi;
        if (nw_out) *nw_out = nw;
        if (!out) return;
        if (bank == 2) {
            str_set(out, "LETTER A");
            out[7] = (char)('A' + wi);
        } else {
            const char *p = W[bank < 2 ? bank : bank - 1];
            int k = wi;
            while (k-- > 0) { while (*p) p++; p++; }
            str_set(out, p);
        }
    }
}

/* Exact Crescent 24-engine Plaity K1..K3 knob unit formatter */
static APP_MINSIZE __attribute__((noinline)) void fmt_plaits_knob_fl(
    int eng, int col, float v, float h_k2, char out[16], int *bip_out, const char **lbl_override)
{
    static const char *const ENUMS[12] = {
        "TRI\0SLOPE\0SQR\0WAVE",
        "BEAM\0TUBE\0DRUM\0BOWL",
        "LP\0BP\0HP",
        "SNAP\0FM\0DRIVE",
        "BODY\0BAL\0WIRE",
        "METAL\0MIX\0NOISE",
        "",
        "SUB\0SAW\0SQR\0PW",
        "8'\0" "8'+4'\0" "4'\0FULL\0SQR",
        "PW10\0PW25\0SQR\0SYNC2\0SYNC5",
        "SLOW\0NORM\0FAST",
        "OCT\0" "5TH\0SUS4\0MIN\0m7\0m9\0m11\0" "6/9\0M9\0M7\0MAJ",
    };
    static const uint8_t ENUM_N[12] = { 4, 4, 3, 3, 3, 3, 1, 4, 5, 5, 3, 11 };
    static const float HZ_SPEC[5][2] = {
        { 32.703f, 7.0f },
        { 2.0f,    7.5f },
        { 16.352f, 9.6667f },
        { 261.63f, 5.0f },
        { 65.406f, 10.0f },
    };
    static const struct { const char *pfx, *sfx; uint8_t lo, span, flags; } INT_SPEC[9] = {
        { 0,      0,     1,  7, 1 },
        { "BNK ", 0,     1,  3, 1 },
        { 0,      " PK", 1,  5, 1 },
        { "INV ", 0,     1, 19, 1 },
        { "#",    0,     1, 15, 1 },
        { 0,      "%",  50, 49, 0 },
        { 0,      "%",  10, 90, 0 },
        { "MAP ", 0,     1,  7, 1 },
        { "#",    0,     1, 31, 2 },
    };
    static const uint8_t FMT[24][3] = {
        { KF_VA_W,    KF_VA_W,     KF_VA_DET }, /* 0  VIRT AN */
        { KF_PCT,     KF_BPCT,     KF_ENUM   }, /* 1  WAVSHP */
        { KF_PCT,     KF_BPCT,     KF_RATIO  }, /* 2  FM */
        { KF_HZ,      KF_PCT,      KF_ST24   }, /* 3  GRAIN */
        { KF_INT,     KF_INT,      KF_INT    }, /* 4  WAVTBL */
        { KF_PCT,     KF_PCT,      KF_PCT    }, /* 5  STRING */
        { KF_HZ,      KF_SWARM_SH, KF_PCT    }, /* 6  SWARM */
        { KF_PCT,     KF_PCT,      KF_ENUM   }, /* 7  MODAL */
        { KF_PCT,     KF_PCT,      KF_INT    }, /* 8  ADDITIVE */
        { KF_INT,     KF_CHORD_V,  KF_ENUM   }, /* 9  CHORD */
        { KF_HZ,      KF_NOISE_Q,  KF_ENUM   }, /* 10 NOISE */
        { KF_PCT,     KF_PART_F,   KF_ST48   }, /* 11 PARTICLE */
        { KF_PCT,     KF_PCT,      KF_ENUM   }, /* 12 BASS DR */
        { KF_PCT,     KF_PCT,      KF_ENUM   }, /* 13 SNARE */
        { KF_HZ,      KF_PCT,      KF_ENUM   }, /* 14 HI-HAT */
        { KF_BPCT,    KF_INT,      KF_ENUM   }, /* 15 SPEECH */
        { KF_HZ,      KF_ENUM,     KF_PCT    }, /* 16 VA VCF */
        { KF_PCT,     KF_INT,      KF_RATIO  }, /* 17 PH DIST */
        { KF_INT,     KF_BPCT,     KF_INT    }, /* 18 TERRAIN */
        { KF_STR_FLT, KF_ENUM,     KF_ENUM   }, /* 19 STR MCH */
        { KF_CHIP_ARP,KF_ENUM,     KF_ENUM   }, /* 20 CHIPTUNE */
        { KF_BPCT,    KF_ENUM,     KF_INT    }, /* 21 SIX-OP 1 */
        { KF_BPCT,    KF_ENUM,     KF_INT    }, /* 22 SIX-OP 2 */
        { KF_BPCT,    KF_ENUM,     KF_INT    }, /* 23 SIX-OP 3 */
    };
    static const uint8_t ARG[24][3] = {
        { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
        { 0, 0, 1 }, { 0, 0, 0 }, { 1, 0, 0 }, { 0, 0, 1 },
        { 0, 0, 2 }, { 3, 0, 11 }, { 2, 0, 2 }, { 0, 0, 0 },
        { 0, 0, 3 }, { 0, 0, 4 }, { 3, 0, 5 }, { 0, 4, 6 },
        { 4, 7, 0 }, { 0, 5, 0 }, { 6, 0, 7 }, { 0, 8, 11 },
        { 0, 9 | 0x80, 11 }, { 0, 10 | 0x80, 8 }, { 0, 10 | 0x80, 8 }, { 0, 10 | 0x80, 8 },
    };
    int32_t pct = (int32_t)(v * 100.0f + 0.5f);
    *bip_out = 0;
    out[0] = 0;
    if (eng == PLAITS_SPEECH && (col == 1 || col == 2)) {
        if (col == 2) {
            str_set(out, speech_bank_name_fl(speech_bank_from_h_fl(v)));
            return;
        }
        {
            int sb = speech_bank_from_h_fl(h_k2);
            int wi = 0, nw = 0;
            speech_word_info_fl(sb, v, 0, &wi, &nw);
            if (nw > 0) {
                char nb[6];
                int z = (sb == 1);
                itoa_dec((int32_t)(wi + (z ? 0 : 1)), out);
                str_append(out, "/");
                itoa_dec((int32_t)(nw - (z ? 1 : 0)), nb);
                str_append(out, nb);
            } else {
                if (lbl_override) *lbl_override = "VOWEL";
                fmt_u_suf(pct, "%", out);
            }
            return;
        }
    }
    if (eng < 0 || eng >= 24 || col < 0 || col > 2) {
        fmt_u_suf(pct, "%", out);
        return;
    }
    {
        uint8_t fmt = FMT[eng][col];
        uint8_t arg = ARG[eng][col];
        switch (fmt) {
        case KF_BPCT:
            *bip_out = 1;
            fmt_signed((pct - 50) * 2, "%", out);
            break;
        case KF_RATIO:
            fmt_ratio_x(out, plaits_fm_ratio(v));
            break;
        case KF_HZ:
            fmt_hz_short_fl(out, HZ_SPEC[arg][0] * fm_exp2f(HZ_SPEC[arg][1] * v));
            break;
        case KF_INT: {
            int fl = INT_SPEC[arg].flags;
            if (fl == 2) {
                int idx = (int)clampi((int32_t)(v * 1.02f * 32.0f), 0, 31) + 1;
                out[0] = '#'; out[1] = (char)('0' + idx / 10); out[2] = (char)('0' + idx % 10); out[3] = 0;
            } else {
                int32_t n = (int32_t)INT_SPEC[arg].lo +
                    (fl ? clampi((int32_t)(v * ((float)INT_SPEC[arg].span + 0.99f)), 0, INT_SPEC[arg].span)
                        : (int32_t)(v * (float)INT_SPEC[arg].span + 0.5f));
                sel_pfx_int_fl(out, INT_SPEC[arg].pfx, n, INT_SPEC[arg].sfx);
            }
            break;
        }
        case KF_ENUM: {
            uint8_t ei = arg & 0x7Fu;
            int n = ENUM_N[ei], idx = (int)clampi((int32_t)(v * ((float)n - 0.01f)), 0, n - 1);
            const char *p = ENUMS[ei];
            *bip_out = (arg & 0x80u) != 0u;
            while (idx-- > 0) { while (*p) p++; p++; }
            str_set(out, p);
            break;
        }
        case KF_VA_W:
            if (v < 0.08f) str_set(out, "SAW");
            else if (v < 0.62f) sel_pfx_int_fl(out, "SW ", (int32_t)(v * 150.0f + 0.5f), "%");
            else if (v < 0.70f) str_set(out, "SQR");
            else sel_pfx_int_fl(out, "PW ", 50 + (int32_t)((v - 0.66f) * 140.0f), "%");
            break;
        case KF_VA_DET:
            *bip_out = 1;
            fmt_st_ex_fl(out, fl_plaits_va_detune_st(v), "UNI", "c", "st");
            break;
        case KF_ST24:
            *bip_out = 1;
            fmt_st_ex_fl(out, -24.0f + 48.0f * v, "0st", "c", "st");
            break;
        case KF_ST48:
            sel_pfx_int_fl(out, 0, (int32_t)(48.0f * v * v + 0.5f), "st");
            break;
        case KF_CHORD_V:
            if (v < 0.50f) sel_pfx_int_fl(out, "ORG ", 1 + clampi((int32_t)(v * 7.99f), 0, 3), 0);
            else sel_pfx_int_fl(out, "WT ", 1 + clampi((int32_t)((v - 0.50f) * 15.99f), 0, 7), 0);
            break;
        case KF_NOISE_Q: {
            int32_t d = (int32_t)(5.0f * fm_exp2f(v * 6.0f) + 0.5f);
            sel_pfx_int_fl(out, "Q ", d / 10, 0);
            if (d < 100) { char f[4]; str_append(out, "."); itoa_dec(d % 10, f); str_append(out, f); }
            break;
        }
        case KF_PART_F:
            if (v < 0.50f) sel_pfx_int_fl(out, "AP ", (int32_t)((1.0f - v * 2.0f) * 100.0f + 0.5f), "%");
            else sel_pfx_int_fl(out, "Q ", 1 + (int32_t)(fm_exp2f((v - 0.5f) * 10.0f) + 0.5f), 0);
            break;
        case KF_STR_FLT:
            *bip_out = 1;
            if (v < 0.46f) sel_pfx_int_fl(out, "LP ", (int32_t)((0.5f - v) * 200.0f + 0.5f), "%");
            else if (v <= 0.54f) str_set(out, "FLAT");
            else sel_pfx_int_fl(out, "HP ", (int32_t)((v - 0.5f) * 200.0f + 0.5f), "%");
            break;
        case KF_CHIP_ARP: {
            static const char *const CD[4] = { "UP ", "DN ", "UD ", "RN " };
            int p = (int)clampi((int32_t)(v * 11.99f), 0, 11);
            sel_pfx_int_fl(out, CD[p / 3], 1 << (p % 3), 0);
            break;
        }
        case KF_SWARM_SH:
            if (v < 0.10f) str_set(out, "SINE");
            else if (v > 0.90f) str_set(out, "SAW");
            else fmt_u_suf(pct, "%", out);
            break;
        default:
            fmt_u_suf(pct, "%", out);
            break;
        }
    }
}

static void draw_screen_edit(void)
{
    static const char *const RINGY_SHORT[4] = { "MDL", "SYM", "STR", "FM" };
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], hdr_r[16], vka[14], vks[14], vt[4][16];
    int i;
    int is_pl = mch_is_plaits(c->machine);
    int pl_sub = is_pl ? mch_plaits_sub_idx(c->machine) : 0;
    hdr_r[0] = 0;
    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    uint8_t sm = (c->smpl_mode < N_SMODE) ? c->smpl_mode : SMODE_PLAY;
    if (c->machine == MCH_SAMPLE) {
        str_set(title, sample_bank_name(&g_sbank, c->sub));
        str_set(hdr_r, SMODE_NAMES[sm]);
        refresh_sample_viz(c->sub);
    } else if (is_pl) {
        str_set(title, "PLAITY ");
        str_append(title, PL_SUB_NAMES[pl_sub]);
    } else {
        str_set(title, MCH_NAMES[c->machine]);
    }

    float k0 = (float)knob_val_u8(last_trk, PL_K1, c->k[0]) * 0.01f;
    float k1 = (float)knob_val_u8(last_trk, PL_K2, c->k[1]) * 0.01f;
    float k2 = (float)knob_val_u8(last_trk, PL_K3, c->k[2]) * 0.01f;
    float k3 = (float)knob_val_u8(last_trk, PL_K4, c->k[3]) * 0.01f;
    int32_t sub_v = knob_val_u8(last_trk, PL_SUB, c->sub);
    if (sub_v > 100 && c->machine != MCH_SAMPLE) sub_v = 100;
    float pk = g_vviz.peak[last_trk];

    /* 1. Render visual first (Crescent visuals scaled cleanly in right viewport x=64..234) */
    if (c->machine == MCH_SAMPLE) {
        const int32_t x0 = 68, x1 = 230, w = x1 - x0, y0 = 44, y1 = 152, cy = 98, half_h = 50;
        cv_line(x0, cy, x1, cy, C_LINE);
        if (sm == SMODE_PLAY) {
            int32_t st_x = x0 + ((int32_t)c->k[1] * 81) / 100;
            int32_t dec_bin = 8 + ((int32_t)c->k[2] * 56) / 100;
            for (i = 0; i < 64; i++) {
                int32_t sx = x0 + (i * w) / 63;
                int32_t h = ((int32_t)smpl_viz_env[i] * half_h) / 255;
                if (h < 1) h = 1;
                uint16_t col = (i <= dec_bin) ? FL_ORANGE : FL_ORANGE_DIM;
                cv_line(sx, cy - h, sx, cy + h, col);
            }
            cv_line(st_x, 42, st_x, 154, pk > 0.04f ? FL_YELLOW : FL_WHITE);
        } else {
            /* Crescent 1161fc9 Granular live grain visualization (SCAN / CLOUD / HIT) */
            float scan_u = -1.0f, g_u[SAMPLE_MAX_GRAINS], g_env[SAMPLE_MAX_GRAINS];
            uint8_t g_rev[SAMPLE_MAX_GRAINS];
            int ng = voice_sample_gran_viz((int)last_trk, &scan_u, g_u, g_env, g_rev);
            float anc_u = (sm == SMODE_SCAN) ? (scan_u >= 0.0f ? scan_u : (k0 < 0.48f ? 1.0f : 0.0f)) : k0;
            float spread = (sm == SMODE_SCAN) ? (k3 * 0.25f) : (sm == SMODE_CLOUD ? (k3 * 0.45f) : (k3 * 0.50f));
            int32_t x_anc = x0 + (int32_t)(anc_u * (float)w);
            int32_t x_lo = x_anc - (int32_t)(spread * (float)w);
            int32_t x_hi = x_anc + (int32_t)(spread * (float)w);
            if (x_lo < x0) x_lo = x0;
            if (x_hi > x1) x_hi = x1;
            for (i = 0; i < 64; i++) {
                int32_t sx = x0 + (i * w) / 63;
                int32_t h = ((int32_t)smpl_viz_env[i] * half_h) / 255;
                if (h < 1) h = 1;
                uint16_t col = (sx >= x_lo && sx <= x_hi) ? FL_ORANGE_DIM : C_DIM;
                cv_line(sx, cy - h, sx, cy + h, col);
            }
            /* Spray / chaos / rand bracket */
            if (x_hi > x_lo + 2) {
                cv_line(x_lo, y0 - 1, x_hi, y0 - 1, FL_ORANGE_DIM);
                cv_line(x_lo, y1 + 1, x_hi, y1 + 1, FL_ORANGE_DIM);
                cv_line(x_lo, y0 - 1, x_lo, y0 + 3, FL_ORANGE);
                cv_line(x_lo, y1 - 3, x_lo, y1 + 1, FL_ORANGE);
                cv_line(x_hi, y0 - 1, x_hi, y0 + 3, FL_ORANGE);
                cv_line(x_hi, y1 - 3, x_hi, y1 + 1, FL_ORANGE);
            }
            /* Live active grains */
            for (i = 0; i < ng; i++) {
                int32_t gx = x0 + (int32_t)(g_u[i] * (float)w);
                int32_t gh = (int32_t)(g_env[i] * (float)half_h * 0.95f);
                if (gx < x0) gx = x0;
                if (gx > x1) gx = x1;
                if (gh < 2) gh = 2;
                if (sm == SMODE_HIT) {
                    cv_line(gx, cy - gh, gx, cy + gh, g_env[i] > 0.55f ? FL_WHITE : FL_ORANGE);
                    if (gx + 3 <= x1) cv_line(gx, cy - gh, gx + 3, cy, FL_YELLOW);
                } else {
                    uint16_t gc = g_rev[i] ? FL_YELLOW : FL_ORANGE;
                    cv_line(gx, cy - gh, gx, cy + gh, gc);
                    if (gx > x0 + 2 && gx < x1 - 2) {
                        cv_line(gx - 2, cy, gx, cy - gh, gc);
                        cv_line(gx, cy - gh, gx + 2, cy, gc);
                    }
                    cv_rect(gx - 1, cy - gh - 1, 2, 2, FL_WHITE);
                }
            }
            /* Anchor / scan cursor in crisp white */
            cv_line(x_anc, y0, x_anc, y1, FL_WHITE);
            cv_pset(x_anc - 1, y0 - 2, FL_WHITE); cv_pset(x_anc, y0 - 1, FL_WHITE); cv_pset(x_anc + 1, y0 - 2, FL_WHITE);
        }
    } else if (is_pl) {
        draw_plaity_viz(c->machine);
        if (c->machine >= MCH_PL_SIXOP1 && c->machine <= MCH_PL_SIXOP3) {
            int bank = (int)(c->machine - MCH_PL_SIXOP1);
            plaits_sixop_patch_name(bank, k2, hdr_r);
            if (!lui_cap) cv_text(66, 28, &FONT_XS, pv_sixop_const_name(bank, k2), C_DIM);
        } else if (c->machine == MCH_PL_SPEECH) {
            speech_word_info_fl(speech_bank_from_h_fl(k2), k1, hdr_r, 0, 0);
        }
    } else if (c->machine == MCH_RAINS) {
        draw_rains_viz(0.78f, (float)sub_v * 0.01f);
    } else if (c->machine == MCH_SWARMZ) {
        draw_swarmz_viz(0.5f, (float)sub_v * 0.01f);
    } else if (c->machine == MCH_RIFTIA) {
        draw_riftia_viz(0.0f, (float)sub_v * 0.01f);
    } else if (c->machine == MCH_DRYAD) {
        (void)pv_begin_frame(0, 0, 0);
        draw_dryad_viz(k0, k1, k2, k3, 0.25f, (float)sub_v * 0.01f, pv_hit_env, 0);
    } else if (c->machine == MCH_TRYAD) {
        (void)pv_begin_frame(0, 0, 0);
        draw_tryad_viz(k0, k1, k2, k3, 0.25f, (float)sub_v * 0.01f, pv_hit_env, 0);
    } else if (c->machine == MCH_RINGY) {
        (void)pv_begin_frame(0, 0, 0);
        draw_rings_viz((uint8_t)(c->sub % N_RINGS_MODEL), k0, k1, k2, k3,
                       pv_hit_env, pk > 0.015f, pv_anim_t, 2);
    } else {
        /* LXR-02 drum machines: live oscilloscope in right viewport */
        cv_line(68, 98, 230, 98, C_LINE);
        int32_t px = 68, py = 98;
        for (i = 0; i < 64; i++) {
            int32_t sx = 68 + (i * 162) / 63;
            int32_t sy = 98 - (int32_t)(g_vviz.wave[i] * 50.0f);
            if (sy < 38) sy = 38;
            if (sy > 158) sy = 158;
            if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
            px = sx; py = sy;
        }
        if (pk > 0.05f) cv_line(68, 46, 68, 150, FL_YELLOW);
    }

    /* 2. Crisp 1:1 Header + Left KA/KS stack + Bottom K1..K4 */
    draw_header(badge, title, hdr_r[0] ? hdr_r : 0,
                (c->machine == MCH_SAMPLE && sm != SMODE_PLAY) ? FL_YELLOW : (hdr_r[0] ? FL_WHITE : C_GRAY));

    const char *ka_lbl = "TYPE";
    float ka_norm = 0.0f;
    uint16_t ka_col = FL_ORANGE;
    uint8_t ka_ld = LD_NONE;
    if (c->machine >= MCH_LXR_CYM && c->machine <= MCH_LXR_SNARE) {
        int li = (int)(c->machine - MCH_LXR_CYM);
        ka_lbl = "TYPE";
        str_set(vka, LXR_SUB_SHORT[li]);
        ka_norm = (float)li / (float)(N_LXR_SUB - 1);
    } else if (is_pl) {
        ka_lbl = "TYPE";
        str_set(vka, PL_SUB_SHORT[pl_sub]);
        ka_norm = (float)pl_sub / (float)(N_PL_SUB - 1);
    } else if (c->machine == MCH_SAMPLE) {
        int32_t ns = (int32_t)(g_sbank.count > 1u ? g_sbank.count - 1u : 1u);
        ka_lbl = "SMPL";
        vka[0] = 'S'; itoa_dec((int32_t)(c->sub + 1u), vka + 1);
        ka_norm = (float)c->sub / (float)ns;
        ka_col = knob_col_for(last_trk, PL_SUB);
    } else if (c->machine == MCH_RINGY) {
        ka_lbl = "MODEL";
        str_set(vka, RINGY_SHORT[c->sub & 3u]);
        ka_norm = (float)(c->sub & 3u) / 3.0f;
    } else if (c->machine == MCH_RAINS) {
        ka_lbl = "BODY";
        str_set(vka, rains_body_label((float)sub_v * 0.01f));
        ka_norm = (float)sub_v * 0.01f;
        ka_col = knob_col_for(last_trk, PL_SUB);
        ka_ld = LD_OSC_KA;
    } else if (c->machine == MCH_DRYAD) {
        ka_lbl = "MORPH";
        str_set(vka, dryad_morph_label((float)sub_v * 0.01f));
        ka_norm = (float)sub_v * 0.01f;
        ka_col = knob_col_for(last_trk, PL_SUB);
        ka_ld = LD_OSC_KA;
    } else if (c->machine == MCH_TRYAD) {
        ka_lbl = "MORPH";
        str_set(vka, tryad_morph_label((float)sub_v * 0.01f));
        ka_norm = (float)sub_v * 0.01f;
        ka_col = knob_col_for(last_trk, PL_SUB);
        ka_ld = LD_OSC_KA;
    } else {
        ka_lbl = (c->machine == MCH_SWARMZ) ? "MOD" : "TWIST";
        fmt_u_suf(sub_v, "%", vka);
        ka_norm = (float)sub_v * 0.01f;
        ka_col = knob_col_for(last_trk, PL_SUB);
        ka_ld = LD_OSC_KA;
    }
    int32_t tn = knob_val_s8(last_trk, PL_TUNE, c->tune);
    fmt_signed(tn, "st", vks);
    draw_side_knobs(ka_lbl, vka, ka_norm, 0, ka_col, ka_ld,
                    "PITCH", vks, (float)(tn + 24) / 48.0f, 1, knob_col_for(last_trk, PL_TUNE), LD_OSC_PITCH);

    for (i = 0; i < 4; i++) {
        static const char *const SYM_CHORD[11] = { "OCT", "5TH", "SUS4", "MIN", "m7", "m9", "m11", "6/9", "M9", "M7", "MAJ" };
        int32_t kv = knob_val_u8(last_trk, (uint8_t)(PL_K1 + i), c->k[i]);
        float fv = (float)kv * 0.01f;
        uint8_t ld = (uint8_t)(LD_OSC_K1 + i);
        uint16_t kcol = knob_col_for(last_trk, (uint8_t)(PL_K1 + i));
        uint8_t rm = c->sub & 3u;
        const char *klbl = (c->machine == MCH_RINGY) ? ringy_k_label(rm, i) : MCH_K_LABELS[c->machine][i];
        int bip = 0;
        if (c->machine == MCH_SAMPLE) {
            if (sm == SMODE_PLAY) {
                if (i == 0) { fmt_signed((kv - 50) * 12 / 50, "st", vt[i]); bip = 1; }
                else fmt_u_suf(kv, "%", vt[i]);
            } else if (sm == SMODE_SCAN) {
                static const char *const L_SCAN[4] = { "SPEED", "SIZE", "DENS", "SPRAY" };
                klbl = L_SCAN[i];
                if (i == 0) {
                    float sp = (fv - 0.5f) * 2.0f;
                    bip = 1;
                    if (sp > -0.04f && sp < 0.04f) str_set(vt[i], "FRZ");
                    else {
                        float r = (sp > 0.0f ? (sp - 0.04f) : (sp + 0.04f)) * (2.0f / 0.96f);
                        int32_t d10 = (int32_t)fm_floorf((r < 0.0f ? -r : r) * 10.0f + 0.5f);
                        vt[i][0] = r < 0.0f ? '-' : '+';
                        vt[i][1] = (char)('0' + (d10 / 10));
                        vt[i][2] = '.';
                        vt[i][3] = (char)('0' + (d10 % 10));
                        vt[i][4] = 'X'; vt[i][5] = 0;
                    }
                } else if (i == 1) fmt_time_fl(vt[i], 0.014f + fv * fv * 0.206f);
                else if (i == 2) fmt_hz_short_fl(vt[i], 3.0f + fv * fv * 33.0f);
                else fmt_u_suf(kv, "%", vt[i]);
            } else if (sm == SMODE_CLOUD) {
                static const char *const L_CLOUD[4] = { "POS", "SIZE", "DENS", "CHAOS" };
                klbl = L_CLOUD[i];
                if (i == 1) fmt_time_fl(vt[i], 0.016f + fv * fv * 0.204f);
                else if (i == 2) fmt_hz_short_fl(vt[i], 3.0f + fv * fv * 33.0f);
                else fmt_u_suf(kv, "%", vt[i]);
            } else { /* SMODE_HIT */
                static const char *const L_HIT[4] = { "POS", "SIZE", "RATE", "RAND" };
                klbl = L_HIT[i];
                if (i == 1) fmt_time_fl(vt[i], 0.008f + fv * fv * 0.132f);
                else if (i == 2) {
                    if (fv < 0.03f) str_set(vt[i], "1SHOT");
                    else fmt_hz_short_fl(vt[i], 1.5f + fv * fv * 30.5f);
                } else fmt_u_suf(kv, "%", vt[i]);
            }
        } else if ((c->machine == MCH_SWARMZ || c->machine == MCH_RIFTIA) && i == 2) {
            int ti = (int)((kv * 17 + 50) / 100);
            if (ti < 0) ti = 0; else if (ti > 17) ti = 17;
            str_set(vt[i], RIFTIA_TUNING_NAMES[ti]);
        } else if (c->machine == MCH_DRYAD) {
            if (i == 0) str_set(vt[i], dryad_couple_label(fv));
            else if (i == 1) str_set(vt[i], dryad_drive_label(fv));
            else if (i == 2) {
                float st = fv <= 0.5f ? (-12.0f + 38.0f * fv) : (7.0f + 34.0f * (fv - 0.5f));
                fmt_ratio_x(vt[i], fm_exp2f(st * (1.0f / 12.0f)));
            } else str_set(vt[i], dryad_filter_label(fv));
        } else if (c->machine == MCH_TRYAD) {
            if (i == 0) str_set(vt[i], tryad_couple_label(fv));
            else if (i == 1) str_set(vt[i], tryad_drive_label(fv));
            else if (i == 2) str_set(vt[i], tryad_ratio_label(fv));
            else str_set(vt[i], tryad_filter_label(fv));
        } else if (c->machine == MCH_RINGY) {
            if (i == 0 && rm == RINGS_MODEL_FM) {
                fmt_ratio_x(vt[i], plaits_fm_ratio(fv));
            } else if (i == 0 && rm == RINGS_MODEL_SYMPATHETIC) {
                int idx = (int)(fv * 10.99f);
                if (idx < 0) idx = 0; else if (idx > 10) idx = 10;
                str_set(vt[i], SYM_CHORD[idx]);
            } else if (i == 2 && fv >= 0.995f) {
                str_set(vt[i], "INF");
            } else if (i == 3 && rm == RINGS_MODEL_FM) {
                bip = 1;
                fmt_signed((kv - 50) * 2, "%", vt[i]);
            } else {
                fmt_u_suf(kv, "%", vt[i]);
            }
        } else if (is_pl) {
            if (i == 3) {
                if (fv < 0.005f) str_set(vt[i], "OFF");
                else fmt_u_suf(kv, "%", vt[i]);
            } else {
                fmt_plaits_knob_fl(mch_to_plaits_eng(c->machine), i, fv, k2, vt[i], &bip, &klbl);
            }
        } else {
            fmt_u_suf(kv, "%", vt[i]);
        }
        draw_dial_lfo(KNOB_COL(i), KNOB_Y, KNOB_RAD, fv, bip, klbl, vt[i], kcol, ld);
    }
}

/* ENV button: Dedicated Track AMP Envelope (PRESET=Mode, KA=Choke, KS=Curve, K1..K4=Atk/Hold/Dec/Lvl) */
static void draw_screen_env(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], vka[12], vks[12], v0[14], v1[14], v2[14], v3[14];
    int32_t atk = knob_val_u8(last_trk, PL_ATK,   c->atk);
    int32_t hld = knob_val_u8(last_trk, PL_HOLD,  c->hold);
    int32_t dec = knob_val_u8(last_trk, PL_DECAY, c->decay);
    int32_t lvl = knob_val_u8(last_trk, PL_LEVEL, c->level);

    draw_env_ahd_fl(c->env_mode, (float)atk * 0.01f, (float)hld * 0.01f, (float)dec * 0.01f,
                    (float)c->env_curve * 0.01f, g_vviz.env_amp[last_trk]);

    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, "AMP ");
    str_append(title, EMODE_NAMES[c->env_mode < N_EMODE ? c->env_mode : 0]);
    draw_header(badge, title, 0, C_GRAY);

    if (c->choke == 0u) str_set(vka, "OFF");
    else { vka[0] = 'G'; vka[1] = (char)('0' + c->choke); vka[2] = 0; }
    if (c->env_curve < 14u) str_set(vks, "EXP");
    else if (c->env_curve > 86u) str_set(vks, "LOG");
    else if (c->env_curve >= 46u && c->env_curve <= 54u) str_set(vks, "LIN");
    else fmt_u_suf(c->env_curve, "%", vks);
    draw_side_knobs("CHOKE", vka, (float)c->choke * 0.5f, 0, FL_ORANGE, LD_NONE,
                    "CURVE", vks, (float)c->env_curve * 0.01f, 0, FL_ORANGE, LD_ENV_CRV);

    {
        float a01 = (float)atk * 0.01f, h01 = (float)hld * 0.01f, d01 = (float)dec * 0.01f;
        if (atk <= 1) str_set(v0, "0ms");
        else fmt_time_fl(v0, 0.002f + a01 * a01 * 1.40f);
        if (c->env_mode != EMODE_AHD) str_set(v1, "--");
        else if (hld == 0) str_set(v1, "0ms");
        else fmt_time_fl(v1, h01 * h01 * 0.90f);
        if (dec >= 100) str_set(v2, "INF");
        else fmt_time_fl(v2, 0.025f + d01 * d01 * 6.50f);
        fmt_u_suf(lvl, "%", v3);
    }
    draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)atk * 0.01f, 0, "ATK",   v0, knob_col_for(last_trk, PL_ATK), LD_ENV_ATK);
    draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)hld * 0.01f, 0, "HOLD",  v1, c->env_mode == EMODE_AHD ? knob_col_for(last_trk, PL_HOLD) : C_DIM, LD_ENV_HOLD);
    draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)dec * 0.01f, 0, "DCY",   v2, knob_col_for(last_trk, PL_DECAY), LD_ENV_DEC);
    draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD, (float)lvl * 0.01f, 0, "LEVEL", v3, knob_col_for(last_trk, PL_LEVEL), LD_MIX_LVL);
}

/* SEL button: Dedicated Track FILTER — exact Crescent lib/filter_multi.h 6 modes (PRESET=Type, KA=Glide, KS=Keytrk) */
static void draw_screen_flt(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], vka[12], vks[12], v0[14], v1[14], v2[14], v3[14];
    int i;
    int32_t cut  = knob_val_u8(last_trk, PL_CUTOFF,  c->cutoff);
    int32_t res  = knob_val_u8(last_trk, PL_RESO,    c->reso);
    int32_t gld  = knob_val_u8(last_trk, PL_GLIDE,   c->glide);
    int32_t fenv = knob_val_u8(last_trk, PL_FLT_ENV, c->flt_env);
    int32_t fdec = knob_val_u8(last_trk, PL_FLT_DEC, c->flt_dec);
    uint8_t ft   = c->flt_type < N_FLT ? c->flt_type : FLT_LP24;
    int is_bip   = flt_is_bipolar_reso(ft);
    float cut01  = (float)cut * 0.01f;
    float res01  = (float)res * 0.01f;
    float f_reso = is_bip ? ((res01 - 0.5f) * 2.0f) : res01;
    float env_off = ((float)fenv - 50.0f) * 0.016f * g_vviz.env_flt[last_trk];
    float cut_live = fm_clampf(cut01 + env_off, 0.0f, 1.0f);
    float cut_hz = 20.0f * fm_exp2f(cut01 * 9.81378f);
    float live_hz = 20.0f * fm_exp2f(cut_live * 9.81378f);

    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, "FLT ");
    str_append(title, FLT_NAMES[ft]);
    draw_header(badge, title, 0, C_GRAY);

    if (gld == 0) str_set(vka, "OFF");
    else fmt_time_fl(vka, fl_glide_time_s((uint8_t)gld));
    fmt_u_suf(c->flt_keytrk, "%", vks);
    draw_side_knobs("GLIDE", vka, (float)gld * 0.01f, 0, knob_col_for(last_trk, PL_GLIDE), LD_FLT_GLD,
                    "KEY",   vks, (float)c->flt_keytrk * 0.01f, 0, FL_ORANGE, LD_FLT_KEY);

    /* Exact Crescent closed-form |H(jw)| across 20 Hz .. 18 kHz in right viewport (x=68..232, y=42..150) */
    cv_line(68, 150, 232, 150, C_LINE);
    {
        float inv_gc = 1.0f / fm_tanf(FM_PI * live_hz * (1.0f / 44100.0f));
        float abs_r = fm_fabsf(f_reso);
        float u_r = 1.0f - abs_r, r2s = abs_r * abs_r;
        float k_raw = 2.0f * u_r * u_r - 0.24f * (r2s * r2s);
        float k_plot = k_raw > 0.03f ? k_raw : 0.03f;
        float in_g = abs_r > 0.60f ? (1.0f - 0.35f * (abs_r - 0.60f) * (1.0f / 0.40f)) : 1.0f;
        float notch_c = -1.0f;
        if (ft == FLT_NOTCH && f_reso < 0.0f) {
            float ramp = abs_r < 0.15f ? (abs_r * (1.0f / 0.15f)) : 1.0f;
            float pk = k_raw > 0.36f ? k_raw : 0.36f;
            notch_c = ramp * pk;
        }
        float lad_k = f_reso * 4.75f;
        float lad_k_plot = lad_k < 3.92f ? lad_k : 3.92f;
        float kc = lad_k < 3.0f ? lad_k : 3.0f;
        float taper = f_reso > 0.65f ? (1.0f - 0.55f * (f_reso - 0.65f) * (1.0f / 0.35f)) : 1.0f;
        float lad_comp = 1.0f + kc * 0.40f * taper;
        int32_t px = 68, py = 110;
        for (i = 0; i <= 54; i++) {
            float u = (float)i * (1.0f / 54.0f);
            int32_t sx = 68 + (i * 164) / 54;
            float f_hz = 20.0f * fm_exp2f(u * 9.81378f);
            float mag = 1.0f;
            if (ft == FLT_COMB) {
                mag = filter_multi_comb_mag(live_hz, f_reso, f_hz, 44100.0f);
            } else if (ft == FLT_LP24) {
                float r = fm_tanf(FM_PI * f_hz * (1.0f / 44100.0f)) * inv_gc;
                float r2 = r * r;
                float re = 1.0f + lad_k_plot - 6.0f * r2 + r2 * r2;
                float im = 4.0f * r * (1.0f - r2);
                float den = fm_sqrtf(re * re + im * im);
                mag = den > 1e-4f ? (lad_comp / den) : 6.0f;
            } else {
                float r = fm_tanf(FM_PI * f_hz * (1.0f / 44100.0f)) * inv_gc;
                float r2 = r * r, a = 1.0f - r2, kr = k_plot * r;
                float den = fm_sqrtf(a * a + kr * kr);
                float num;
                if (ft == FLT_LP12) num = in_g;
                else if (ft == FLT_HP12) num = r2 * in_g;
                else if (ft == FLT_BP12) num = (k_raw > 0.36f ? k_raw : 0.36f) * r * in_g;
                else if (notch_c >= 0.0f) num = fm_sqrtf(a * a + ((k_plot + notch_c) * r) * ((k_plot + notch_c) * r)) * in_g;
                else num = fm_fabsf(a) * in_g;
                mag = den > 1e-4f ? (num / den) : 6.0f;
            }
            /* Log-dB mapping: -36 dB .. +18 dB -> y = 148 .. 42 */
            float db = (mag > 0.015f) ? (6.0206f * fm_log2f(mag)) : -36.0f;
            float norm = fm_clampf((db + 36.0f) * (1.0f / 54.0f), 0.0f, 1.0f);
            int32_t sy = 148 - (int32_t)(norm * 106.0f);
            if (i > 0) cv_line(px, py, sx, sy, FL_ORANGE);
            px = sx; py = sy;
        }
        int32_t cx_dot = 68 + (int32_t)(cut_live * 164.0f);
        cv_line(cx_dot, 44, cx_dot, 149, C_LINE);
        cv_rect(cx_dot - 2, 146 - (int32_t)(abs_r * 96.0f), 5, 5, FL_YELLOW);
    }

    fmt_hz_short_fl(v0, cut_hz);
    if (is_bip) fmt_signed((res - 50) * 2, "%", v1);
    else fmt_u_suf(res, "%", v1);
    fmt_signed((fenv - 50) * 2, "%", v2);
    {
        float fd01 = (float)fdec * 0.01f;
        fmt_time_fl(v3, 0.015f + fd01 * fd01 * 2.00f);
    }
    draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, cut01, 0, "CUT", v0, knob_col_for(last_trk, PL_CUTOFF), LD_FLT_CUT);
    draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, res01, is_bip, "RES", v1, knob_col_for(last_trk, PL_RESO), LD_FLT_RES);
    draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)fenv * 0.01f, 1, "F ENV", v2, knob_col_for(last_trk, PL_FLT_ENV), LD_FLT_ENV);
    draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD, (float)fdec * 0.01f, 0, "F DEC", v3, knob_col_for(last_trk, PL_FLT_DEC), LD_FLT_DEC);
}

/* FX button: Dedicated Per-Track Insert FX — Crescent BARK (PRESET=Mode, KA=Route, KS=RM Mix) */
static void draw_screen_tfx(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char badge[6], title[20], rtxt[10], vka[12], vks[12], v0[14], v1[14], v2[14], v3[14];
    int32_t drv  = knob_val_u8(last_trk, PL_DRIVE,     c->drive);
    int32_t lvl  = knob_val_u8(last_trk, PL_BARK_LVL,  c->bark_level);
    int32_t bias = knob_val_u8(last_trk, PL_BARK_BIAS, c->bark_bias);
    int32_t tone = knob_val_u8(last_trk, PL_BARK_TONE, c->bark_tone);
    int32_t rm   = knob_val_u8(last_trk, PL_BARK_RM,   c->bark_rm_mix);
    uint8_t bm   = c->bark_mode < N_BARK ? c->bark_mode : BARK_BYPASS;
    float drv01  = (float)drv * 0.01f;
    float bias01 = (float)bias * 0.01f;
    float tone01 = (float)tone * 0.01f;

    draw_fx_bark_fl(bm, drv01, (float)lvl * 0.01f, bias01, g_vviz.peak[last_trk]);

    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, "BARK ");
    str_append(title, BARK_NAMES[bm]);
    str_set(rtxt, tfx_page ? "2/2 RM" : "1/2");
    draw_header(badge, title, rtxt, tfx_page ? FL_YELLOW : C_GRAY);

    str_set(vka, (c->bark_flags & 1u) ? "PRE" : "POST");
    fmt_u_suf(rm, "%", vks);
    draw_side_knobs("ROUTE", vka, (c->bark_flags & 1u) ? 1.0f : 0.0f, 0, FL_ORANGE, LD_NONE,
                    "RM MIX", vks, (float)rm * 0.01f, 0, knob_col_for(last_trk, PL_BARK_RM), LD_BARK_RM);

    if (!tfx_page) {
        const char *l0 = (bm == BARK_CRUSH) ? "RATE" : "DRIVE";
        const char *l2 = (bm == BARK_CRUSH) ? "BITS" : ((bm == BARK_DRYAD) ? "FOLD" : "BIAS");
        int byp = (bm == BARK_BYPASS);
        uint16_t c0 = knob_col_for(last_trk, PL_DRIVE);
        uint16_t c1 = knob_col_for(last_trk, PL_BARK_LVL);
        uint16_t c2 = knob_col_for(last_trk, PL_BARK_BIAS);
        uint16_t c3 = knob_col_for(last_trk, PL_BARK_TONE);
        if (byp) {
            if (c0 == FL_ORANGE) c0 = C_DIM;
            if (c1 == FL_ORANGE) c1 = C_DIM;
            if (c2 == FL_ORANGE) c2 = C_DIM;
            if (c3 == FL_ORANGE) c3 = C_DIM;
        }
        if (bm == BARK_CRUSH) {
            float rate_hz = drv01 < 0.01f ? 44100.0f : (44100.0f * fm_exp2f(-drv01 * 8.2f));
            float bits = bias01 < 0.01f ? 16.0f : (16.0f * fm_exp2f(-bias01 * 3.8f));
            fmt_hz_short_fl(v0, rate_hz);
            fmt_u_suf(lvl, "%", v1);
            if (bits >= 9.95f) {
                itoa_dec((int32_t)(bits + 0.5f), v2);
                str_append(v2, "b");
            } else {
                fmt_dec1_fl(v2, bits, "b");
            }
        } else {
            int32_t db = byp ? 0 : (int32_t)(6.0206f * fm_log2f(fl_bark_drive_gain(bm, drv01)) + 0.5f);
            if (db <= 0) str_set(v0, "0dB");
            else fmt_signed(db, "dB", v0);
            fmt_u_suf(lvl, "%", v1);
            fmt_u_suf(bias, "%", v2);
        }
        {
            int is_hp = 0;
            float fc = fl_bark_tone_hz(tone01, &is_hp);
            if (fc <= 0.0f) str_set(v3, "FLAT");
            else fmt_filter_hz_fl(v3, is_hp, fc);
        }
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, drv01,  0, l0,      v0, c0, LD_BARK_DRV);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)lvl * 0.01f, 0, "LEVEL", v1, c1, LD_BARK_LVL);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, bias01, 0, l2,      v2, c2, LD_BARK_BIAS);
        draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD, tone01, 1, "TONE",  v3, c3, LD_BARK_TONE);
    } else {
        float r_hz = 20.0f * fm_exp2f(((float)c->bark_rm_freq * 0.01f) * 7.6438f);
        float w01 = (float)c->bark_rm_wave * 0.01f;
        uint16_t c3 = knob_col_for(last_trk, PL_DRIVE);
        const char *l3 = (bm == BARK_CRUSH) ? "RATE" : "DRIVE";
        if (bm == BARK_BYPASS && c3 == FL_ORANGE) c3 = C_DIM;
        fmt_hz_short_fl(v0, r_hz);
        str_set(v1, w01 < 0.12f ? "SINE" : (w01 < 0.38f ? "SIN+TRI" : (w01 < 0.62f ? "TRI" : (w01 < 0.88f ? "TRI+SQR" : "SQR"))));
        str_set(v2, (c->bark_flags & 2u) ? "POST" : "PRE");
        if (bm == BARK_CRUSH) {
            float rate_hz = drv01 < 0.01f ? 44100.0f : (44100.0f * fm_exp2f(-drv01 * 8.2f));
            fmt_hz_short_fl(v3, rate_hz);
        } else {
            int32_t db = (bm == BARK_BYPASS) ? 0 : (int32_t)(6.0206f * fm_log2f(fl_bark_drive_gain(bm, drv01)) + 0.5f);
            if (db <= 0) str_set(v3, "0dB");
            else fmt_signed(db, "dB", v3);
        }
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)c->bark_rm_freq * 0.01f, 0, "FREQ",  v0, FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, w01,                           0, "WAVE",  v1, FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (c->bark_flags & 2u) ? 1.0f : 0.0f, 0, "ORDER", v2, FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD, drv01,                         0, l3,      v3, c3, LD_BARK_DRV);
    }
}

/* Exact Crescent time formatter: "350ms" or "1.4s" */
static void fmt_lfo_time_s(char *out, float sec)
{
    if (sec < 0.995f) {
        fmt_u_suf((int32_t)(sec * 1000.0f + 0.5f), "ms", out);
        return;
    }
    int32_t d10 = (int32_t)(sec * 10.0f + 0.5f);
    char dig[4];
    itoa_dec(d10 / 10, out);
    str_append(out, ".");
    itoa_dec(d10 % 10, dig);
    str_append(out, dig);
    str_append(out, "s");
}

static void fmt_lfo_pitch_depth(char *out, int32_t dp, int uni)
{
    int32_t adp = dp < 0 ? -dp : dp;
    if (adp == 0) { str_set(out, "OFF"); return; }
    float st = fl_lfo_pitch_depth_st((float)adp * 0.01f);
    const char *pfx = uni ? (dp < 0 ? "-" : "+") : "+-";
    if (st < 0.995f) {
        char nb[8];
        str_set(out, pfx);
        itoa_dec((int32_t)(st * 100.0f + 0.5f), nb);
        str_append(out, nb);
        str_append(out, "c");
    } else if (st < 9.95f) {
        int32_t d10 = (int32_t)(st * 10.0f + 0.5f);
        char nb[8], dg[4];
        str_set(out, pfx);
        itoa_dec(d10 / 10, nb);
        str_append(out, nb);
        str_append(out, ".");
        itoa_dec(d10 % 10, dg);
        str_append(out, dg);
        str_append(out, "st");
    } else {
        char nb[8];
        str_set(out, pfx);
        itoa_dec((int32_t)(st + 0.5f), nb);
        str_append(out, nb);
        str_append(out, "st");
    }
}

static void draw_lfo_bevel3d(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t side)
{
    cv_line(x + 1, y + h, x + w, y + h, side);
    cv_line(x + w, y + 1, x + w, y + h, side);
}

static float fl_lfo_shape_at(const track_cfg_t *c, float frac)
{
    uint8_t sh = c->lfo_wave < N_LW ? c->lfo_wave : LW_TRI;
    int oneshot = lfo_is_oneshot(c->lfo_mode);
    if (sh == LW_SQR) return frac < 0.5f ? 1.0f : -1.0f;
    if (sh == LW_ASR) {
        float a = fl_lfo_asr_time_s(c->lfo_asr_a, 0);
        float s = fl_lfo_asr_time_s(c->lfo_asr_s, 1);
        float rel = fl_lfo_asr_time_s(c->lfo_asr_r, 0);
        float per = a + s + rel;
        float t = frac * (per > 0.010f ? per : 0.010f);
        float env;
        if (t < a) env = a > 1e-5f ? (t / a) : 1.0f;
        else if (t < a + s) env = 1.0f;
        else if (t < a + s + rel) env = rel > 1e-5f ? (1.0f - (t - a - s) / rel) : 0.0f;
        else env = 0.0f;
        return oneshot ? env : (env * 2.0f - 1.0f);
    }
    if (oneshot)
        return frac < 0.25f ? (4.0f * frac)
             : (frac < 0.75f ? (2.0f - 4.0f * frac) : (4.0f * frac - 4.0f));
    return 4.0f * fm_fabsf(frac - 0.5f) - 1.0f;
}

/* LFO: Exact Crescent 5-shape layout (PRESET=ASR/SQUARE/STEPS/TRIANGLE/WARBLY, KS=DEST, KA=Shape ctrl, K1..K4) */
static void draw_screen_lfo(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    uint8_t sh = c->lfo_wave < N_LW ? c->lfo_wave : LW_TRI;
    uint8_t ld = c->lfo_dest < N_LDEST ? c->lfo_dest : LD_NONE;
    uint8_t st_pos = 0u, oneshot_done = 0u;
    float step_ph = 0.0f, fade_env = 1.0f;
    const marbles_rseq_t *mseq = voice_lfo_viz_info((int)last_trk, &st_pos, &step_ph, &fade_env, &oneshot_done);
    char badge[6], title[24], vka[10], v0[12], v1[12], v2[12], v3[12];
    int32_t rt = knob_val_u8(last_trk, PL_LFO_RATE,  c->lfo_rate);
    int32_t dp = knob_val_s8(last_trk, PL_LFO_DEPTH, c->lfo_depth);
    float dp01 = (float)(dp < 0 ? -dp : dp) * 0.01f;
    int i;

    badge[0] = 'T'; badge[1] = (char)('1' + last_trk); badge[2] = 0;
    str_set(title, "LFO ");
    str_append(title, LW_NAMES[sh]);
    draw_header(badge, title, ld != LD_NONE ? LDEST_NAMES[ld] : "OFF", ld != LD_NONE ? FL_YELLOW : C_DIM);

    /* Right viewport visual (x=66..234, y=42..154): exact Crescent WARBLY/STEPS or Wu-AA TRI/SQR/ASR */
    if (sh == LW_WARBLY || sh == LW_STEPS) {
        const int32_t x0 = 66, y0 = 44, x1 = 234, y1 = 152;
        int is_steps = (sh == LW_STEPS);
        uint8_t L = is_steps ? ((c->lfo_st_len >= 1u && c->lfo_st_len <= 16u) ? c->lfo_st_len : 8u)
                             : ((c->lfo_mb_len >= 1u && c->lfo_mb_len <= MARBLES_MAX_LEN) ? c->lfo_mb_len : 8u);
        uint8_t head = is_steps ? (uint8_t)(st_pos % L)
                                : (uint8_t)(marbles_rseq_cell(mseq, mseq->step) % L);
        uint8_t cur_st = lfo_st_cur_trk[last_trk] % L;
        int32_t cy = (y0 + y1) / 2, cw = (x1 - x0) / (int32_t)L, xs, prev_y = cy;
        float amp = (float)(y1 - y0) * 0.48f;
        uint32_t tick = (uint32_t)(plat_ms() / 20u);
        uint8_t j;
        if (cw > 22) cw = 22;
        if (cw < 2) cw = 2;
        xs = (x0 + x1) / 2 - (cw * (int32_t)L) / 2;
        cv_line(x0, cy, x1, cy, C_LINE);
        for (j = 0; j < L; j++) {
            float lv;
            int32_t x = xs + (int32_t)j * cw, y;
            if (is_steps) {
                lv = (float)c->lfo_st_val[j] * 0.01f;
            } else {
                uint8_t sl = 0u, q;
                for (q = 0; q < L; q++) if (marbles_rseq_cell(mseq, q) == j) { sl = q; break; }
                lv = marbles_shape(marbles_rseq_slot(mseq, sl), dp01, (float)c->lfo_mb_bias * 0.01f) * 2.0f - 1.0f;
            }
            y = cy - (int32_t)(lv * amp);
            if (y < y0 + 2) y = y0 + 2;
            if (y > y1 - 2) y = y1 - 2;
            if (is_steps) {
                int32_t top = y < cy ? y : cy, h = (y < cy ? cy - y : y - cy) + 1;
                int32_t bx = x + 1, bw = cw - 2;
                if (bw < 2) bw = 2;
                draw_lfo_bevel3d(bx, top, bw, h, j == head ? FL_YELLOW_DIM : FL_ORANGE_DIM);
                if (j == head) {
                    cv_rect(bx, top, bw, h, FL_YELLOW);
                    cv_line(bx, top, bx + bw - 1, top, FL_WHITE);
                } else {
                    cv_rect(bx, top, bw, h, RGB(44, 18, 0));
                    outline(bx, top, bw, h, FL_ORANGE);
                }
                if (j == cur_st) cv_rect(bx, cy - 1, bw, 3, FL_WHITE);
                continue;
            }
            if (j > 0) cv_line(x, prev_y, x, y, FL_ORANGE_DIM);
            if (j == head) {
                /* Crescent WARBLY micro-blur halo + 3D bevel + subtle 1px hum on active step */
                float hit = 1.0f - step_ph * 0.78f;
                int32_t off = (int32_t)fm_floorf((1.5f + 2.4f * dp01) * hit + 0.5f);
                int32_t hum = (hit > 0.25f && (tick & 1u)) ? ((tick & 2u) ? 1 : -1) : 0;
                if (off >= 1) {
                    int32_t inner = off / 2;
                    if (inner < 1) inner = 1;
                    cv_line(x, y - 1 - off,   x + cw - 1, y - 1 - off,   RGB(56, 48, 8));
                    cv_line(x, y + 1 + off,   x + cw - 1, y + 1 + off,   RGB(56, 48, 8));
                    cv_line(x, y - 1 - inner, x + cw - 1, y - 1 - inner, FL_YELLOW_DIM);
                    cv_line(x, y + 1 + inner, x + cw - 1, y + 1 + inner, FL_YELLOW_DIM);
                }
                draw_lfo_bevel3d(x, y - 1 + hum, cw, 3, FL_YELLOW_DIM);
                cv_rect(x, y - 1 + hum, cw, 3, step_ph < 0.20f ? FL_WHITE : FL_YELLOW);
                cv_line(x, y - 1 + hum, x + cw - 1, y - 1 + hum, FL_WHITE);
            } else {
                draw_lfo_bevel3d(x, y - 1, cw, 3, FL_ORANGE_DIM);
                cv_rect(x, y - 1, cw, 3, FL_ORANGE);
            }
            prev_y = y;
        }
    } else {
        const float fx0 = 68.0f, fx1 = 232.0f, fw = fx1 - fx0;
        const float fcy = 98.0f, amp = 44.0f;
        int oneshot = lfo_is_oneshot(c->lfo_mode);
        float fade = (sh == LW_ASR) ? 0.0f : ((float)c->lfo_fade * 0.01f);
        int has_fade = (fm_fabsf(fade) > 0.005f);
        float sign_d = (dp < 0) ? -1.0f : 1.0f;
        float px = fx0, py = fcy;
        cv_line(68, (int32_t)fcy, 232, (int32_t)fcy, C_LINE);
        if (sh == LW_ASR) {
            float a = fl_lfo_asr_time_s(c->lfo_asr_a, 0);
            float s = fl_lfo_asr_time_s(c->lfo_asr_s, 1);
            float rel = fl_lfo_asr_time_s(c->lfo_asr_r, 0);
            float inv_per = 1.0f / ((a + s + rel) > 0.010f ? (a + s + rel) : 0.010f);
            float y_bot = oneshot ? fcy : (fcy + sign_d * amp);
            float y_top = fcy - sign_d * amp;
            float fx_a = fx0 + (a * inv_per) * fw;
            float fx_s = fx_a + (s * inv_per) * fw;
            draw_env_ribbon_fl(fx0, y_bot, fx_a, y_top, FL_ORANGE, FL_ORANGE_DIM);
            if (fx_s > fx_a + 0.25f) draw_env_ribbon_fl(fx_a, y_top, fx_s, y_top, FL_ORANGE, FL_ORANGE_DIM);
            draw_env_ribbon_fl(fx_s, y_top, fx1, y_bot, FL_ORANGE, FL_ORANGE_DIM);
            draw_env_joint_fl(fx_a, y_top, FL_ORANGE);
            if (fx_s > fx_a + 1.5f) draw_env_joint_fl(fx_s, y_top, FL_ORANGE);
        } else {
            if (has_fade) {
                float span = 0.20f + 0.72f * fm_fabsf(fade);
                float xf = fx0 + span * fw;
                int side;
                for (side = -1; side <= 1; side += 2) {
                    float ye = fcy - (float)side * amp;
                    if (fade > 0.0f) {
                        cv_line_aa_clip(fx0, fcy, xf, ye, FL_ORANGE_DIM, 1, 36, 160);
                        cv_line_aa_clip(xf, ye, fx1, ye, FL_ORANGE_DIM, 1, 36, 160);
                    } else {
                        cv_line_aa_clip(fx0, ye, xf, fcy, FL_ORANGE_DIM, 1, 36, 160);
                    }
                }
            }
            for (i = 0; i <= 72; i++) {
                float frac = (float)i * (1.0f / 72.0f);
                float wfrac = has_fade ? (frac * 3.0f - fm_floorf(frac * 3.0f)) : frac;
                float env = 1.0f;
                float v = fl_lfo_shape_at(c, wfrac) * sign_d;
                if (has_fade) {
                    float span = 0.20f + 0.72f * fm_fabsf(fade);
                    float r = frac < span ? (frac / span) : 1.0f;
                    env = fade > 0.0f ? r : (1.0f - r);
                }
                float fx = fx0 + frac * fw;
                float fy = fcy - v * env * amp;
                if (i > 0) draw_env_ribbon_fl(px, py, fx, fy, FL_ORANGE, FL_ORANGE_DIM);
                px = fx; py = fy;
            }
        }
        /* Smooth SDF jewel playhead bead on live phase position */
        float cfrac = fm_clampf(g_vviz.lfo_ph[last_trk], 0.0f, 1.0f);
        float cval = (oneshot && oneshot_done) ? 0.0f : (fl_lfo_shape_at(c, cfrac) * sign_d);
        float cfx = fx0 + cfrac * fw;
        float cfy = fcy - cval * (has_fade ? fade_env : 1.0f) * amp;
        cv_dot_aa_clip(cfx, cfy, 2.5f, FL_YELLOW_DIM, 36, 160);
        cv_dot_aa_clip(cfx, cfy, 1.6f, FL_YELLOW, 36, 160);
        cv_dot_aa_clip(cfx, cfy, 0.7f, FL_WHITE, 36, 160);
    }

    /* Left side knobs (KS=DEST, KA=shape-dependent) + Bottom K1..K4 matching Crescent verbatim */
    const char *ka_lbl = "CLOCK";
    float ka_v = 0.0f;
    if (sh == LW_STEPS) {
        uint8_t L = (c->lfo_st_len >= 1u && c->lfo_st_len <= 16u) ? c->lfo_st_len : 8u;
        uint8_t cur_s = lfo_st_cur_trk[last_trk] % L;
        int32_t di = (rt * (N_LFODIV - 1) + 50) / 100;
        if (di < 0) di = 0; else if (di >= N_LFODIV) di = N_LFODIV - 1;
        ka_lbl = "LENGTH"; itoa_dec(L, vka); ka_v = (float)(L - 1u) / 15.0f;
        str_set(v0, LFODIV_NAMES[di]);
        fmt_signed(c->lfo_st_val[cur_s], "%", v1);
        itoa_dec((int32_t)cur_s + 1, v2);
        draw_side_knobs(ka_lbl, vka, ka_v, 0, FL_ORANGE, LD_NONE,
                        "DEST", LDEST_NAMES[ld], (float)ld / (float)(N_LDEST - 1), 0, ld != LD_NONE ? FL_YELLOW : FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)di / (float)(N_LFODIV - 1), 0, "RATE", v0, knob_col_for(last_trk, PL_LFO_RATE), LD_NONE);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)(c->lfo_st_val[cur_s] + 100) * 0.005f, 1, "VALUE", v1, FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, L > 1u ? (float)cur_s / (float)(L - 1u) : 0.0f, 0, "STEP", v2, FL_ORANGE, LD_NONE);
    } else if (sh == LW_WARBLY) {
        uint8_t L = (c->lfo_mb_len >= 1u && c->lfo_mb_len <= MARBLES_MAX_LEN) ? c->lfo_mb_len : 8u;
        float wk = (float)rt * 0.01f;
        float dv01 = (float)c->lfo_mb_dv * 0.01f;
        ka_lbl = "LENGTH"; itoa_dec(L, vka); ka_v = (float)(L - 1u) / (float)(MARBLES_MAX_LEN - 1u);
        if (wk < 0.495f) str_set(v0, MOD_SYNC_NAMES[fl_mod_hybrid_sync_idx(wk)]);
        else fmt_lfo_time_s(v0, fl_mod_hybrid_period_s(wk, (float)glo.tempo_bpm));
        fmt_deja_vu_fl(v1, dv01);
        fmt_signed(((int32_t)c->lfo_mb_bias - 50) * 2, "%", v2);
        draw_side_knobs(ka_lbl, vka, ka_v, 0, FL_ORANGE, LD_NONE,
                        "DEST", LDEST_NAMES[ld], (float)ld / (float)(N_LDEST - 1), 0, ld != LD_NONE ? FL_YELLOW : FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, wk, 1, "RATE", v0, knob_col_for(last_trk, PL_LFO_RATE), LD_NONE);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, dv01, 1, "DEJA VU", v1, marbles_is_locked(dv01) ? FL_YELLOW : FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)c->lfo_mb_bias * 0.01f, 1, "BIAS", v2, FL_ORANGE, LD_NONE);
    } else if (sh == LW_ASR) {
        uint8_t lm = c->lfo_mode < N_LMODE ? c->lfo_mode : LMODE_FREE;
        ka_lbl = "MODE"; str_set(vka, LMODE_NAMES[lm]); ka_v = (float)lm / (float)(N_LMODE - 1);
        fmt_lfo_time_s(v0, fl_lfo_asr_time_s(c->lfo_asr_a, 0));
        fmt_lfo_time_s(v1, fl_lfo_asr_time_s(c->lfo_asr_s, 1));
        fmt_lfo_time_s(v2, fl_lfo_asr_time_s(c->lfo_asr_r, 0));
        draw_side_knobs(ka_lbl, vka, ka_v, 0, FL_ORANGE, LD_NONE,
                        "DEST", LDEST_NAMES[ld], (float)ld / (float)(N_LDEST - 1), 0, ld != LD_NONE ? FL_YELLOW : FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)c->lfo_asr_a * 0.01f, 0, "ATK", v0, FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)c->lfo_asr_s * 0.01f, 0, "SUS", v1, FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)c->lfo_asr_r * 0.01f, 0, "REL", v2, FL_ORANGE, LD_NONE);
    } else {
        uint8_t lm = c->lfo_mode < N_LMODE ? c->lfo_mode : LMODE_FREE;
        ka_lbl = "CLOCK"; str_set(vka, c->lfo_sync ? "SYNC" : "HZ"); ka_v = c->lfo_sync ? 1.0f : 0.0f;
        if (c->lfo_sync) {
            int sd = (rt * (N_LFOSYNC - 1) + 50) / 100;
            if (sd < 0) sd = 0; else if (sd >= N_LFOSYNC) sd = N_LFOSYNC - 1;
            str_set(v0, LFO_SYNC_NAMES[sd]);
        } else {
            float hz = 0.02f * fm_exp2f((float)rt * 0.01f * 9.965784f);
            if (hz < 9.995f) {
                int32_t c100 = (int32_t)(hz * 100.0f + 0.5f);
                char f[4];
                itoa_dec(c100 / 100, v0); str_append(v0, ".");
                f[0] = (char)('0' + (c100 / 10) % 10); f[1] = (char)('0' + c100 % 10); f[2] = 0;
                str_append(v0, f); str_append(v0, "Hz");
            } else {
                int32_t d10 = (int32_t)(hz * 10.0f + 0.5f);
                char f[4];
                itoa_dec(d10 / 10, v0); str_append(v0, ".");
                itoa_dec(d10 % 10, f); str_append(v0, f); str_append(v0, "Hz");
            }
        }
        str_set(v1, LMODE_NAMES[lm]);
        if (c->lfo_fade == 0) {
            str_set(v2, "OFF");
        } else {
            v2[0] = c->lfo_fade > 0 ? '+' : '-';
            fmt_lfo_time_s(v2 + 1, fl_lfo_fade_time_s((float)c->lfo_fade * 0.01f));
        }
        draw_side_knobs(ka_lbl, vka, ka_v, 0, FL_ORANGE, LD_NONE,
                        "DEST", LDEST_NAMES[ld], (float)ld / (float)(N_LDEST - 1), 0, ld != LD_NONE ? FL_YELLOW : FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)rt * 0.01f, 0, "RATE", v0, knob_col_for(last_trk, PL_LFO_RATE), LD_NONE);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)lm / (float)(N_LMODE - 1), 0, "MODE", v1, FL_ORANGE, LD_NONE);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)(c->lfo_fade + 100) * 0.005f, 1, "FADE", v2, FL_ORANGE, LD_NONE);
    }

    /* K4: SPREAD (on WARBLY) or DEPTH (on all other shapes); fine pitch depth when DEST == OSC PITCH */
    if (ld == LD_OSC_PITCH) {
        fmt_lfo_pitch_depth(v3, dp, sh == LW_ASR && lfo_is_oneshot(c->lfo_mode));
    } else if (sh == LW_WARBLY) {
        if (dp <= 0) str_set(v3, "OFF");
        else fmt_u_suf(dp, "%", v3);
    } else {
        fmt_signed(dp, "%", v3);
    }
    draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD,
                  (sh == LW_WARBLY) ? dp01 : ((float)(dp + 100) * 0.005f),
                  (sh == LW_WARBLY) ? 0 : 1,
                  (sh == LW_WARBLY) ? "SPREAD" : "DEPTH",
                  v3, knob_col_for(last_trk, PL_LFO_DEPTH), LD_NONE);
}

/* ARP button -> TRIG screen (4x4 step grid, OCT-/OCT+ pages; KS=NOTE, KA=N.LEN, K1..K4=PROB/MICRO/RETRIG/VEL) */
static void draw_screen_trig(void)
{
    char badge[6], pg[10], vka[8], vks[8], v1[8], v2[8], v3[8];
    int s;
    if (sel_bus < N_TRACKS) { badge[0] = 'T'; badge[1] = (char)('1' + sel_bus); badge[2] = 0; }
    else if (sel_bus == BUS_FX1) str_set(badge, "FX1");
    else if (sel_bus == BUS_FX2) str_set(badge, "FX2");
    else str_set(badge, "MST");

    uint8_t len = active_lane_len(sel_bus);
    uint8_t npages = (uint8_t)(((len > 0u ? len : 1u) + 15u) >> 4);
    pg[0] = (char)('1' + step_page); pg[1] = '/'; pg[2] = (char)('0' + npages); pg[3] = 0;
    draw_header(badge, "TRIG", pg, FL_WHITE);

    if (sel_bus < N_TRACKS) {
        const track_cfg_t *tc = &pat.trk[sel_bus];
        int32_t disp_note = (int32_t)tc->base_note;
        uint16_t note_col = FL_ORANGE;
        if (held_step >= 0) {
            const step_t *hst = &pat.steps[sel_bus][held_step];
            if (hst->note > 0) {
                disp_note = (int32_t)hst->note;
                if (hst->note != (int8_t)tc->base_note) note_col = FL_YELLOW;
            }
        }
        int32_t nl = knob_val_u8(sel_bus, PL_NOTE_LEN, tc->note_len);
        if (nl < 0) nl = 0;
        if (nl >= N_NLEN) nl = N_NLEN - 1;
        fmt_midi_note(disp_note, vks);
        str_set(vka, NLEN_NAMES[nl]);
        draw_side_knobs("N.LEN", vka, (float)nl / (float)(N_NLEN - 1), 0, knob_col_for(sel_bus, PL_NOTE_LEN), LD_NONE,
                        "NOTE",  vks, (float)(disp_note - 12) / 96.0f, 0, note_col, LD_NONE);
    } else {
        draw_side_knobs("N.LEN", "---", 0.0f, 0, C_DIM, LD_NONE,
                        "NOTE",  "---", 0.0f, 0, C_DIM, LD_NONE);
    }

    /* Minimal page dots in right viewport */
    {
        int32_t total_w = (int32_t)npages * 12 - 4;
        int32_t x0 = 150 - total_w / 2;
        int p;
        for (p = 0; p < (int)npages; p++)
            cv_rect(x0 + p * 12, 34, 8, 3, p == (int)step_page ? FL_ORANGE : C_DIM);
    }

    /* Clean Digitakt 4x4 geometric step squares in x=68..232 */
    uint8_t cur_s = trk_step[sel_bus];
    uint8_t cur_prev = cur_s > 0u ? (uint8_t)(cur_s - 1u) : (uint8_t)(len - 1u);
    for (s = 0; s < 16; s++) {
        int sidx = (int)step_page * 16 + s;
        int32_t x = 68 + (s & 3) * 42;
        int32_t y = 48 + (s >> 2) * 26;
        int on = (sidx < (int)len) && lane_step_is_trig(&pat, sel_bus, (uint8_t)sidx);
        int is_acc = on && (sel_bus < N_TRACKS) && (pat.trk[sel_bus].seq_mode == SEQM_EUCLID) &&
                     euclid_step_accent(&pat.trk[sel_bus], (uint8_t)sidx);
        int custom_trig = (sel_bus < N_TRACKS) && (
            (pat.steps[sel_bus][sidx].note > 0 && pat.steps[sel_bus][sidx].note != (int8_t)pat.trk[sel_bus].base_note) ||
            (pat.steps[sel_bus][sidx].cond_micro != ((7u << 4) | COND_100)) ||
            ((pat.steps[sel_bus][sidx].flags & (SF_RETRIG_MASK | SF_COND_HI_MASK)) != 0u));
        int pl = on && (plock_step_has(&pat, sel_bus, (uint8_t)sidx) || custom_trig);
        int is_cur = seq_running && (sidx == (int)cur_prev);
        int is_held = (sidx == (int)held_step);
        if (is_cur) {
            cv_rect(x, y, 36, 18, FL_YELLOW);
        } else if (on) {
            cv_rect(x, y, 36, 18, FL_ORANGE);
            if (is_acc) outline(x, y, 36, 18, FL_YELLOW);
            if (pl) cv_rect(x + 15, y + 6, 6, 6, C_BLACK);
        } else {
            outline(x, y, 36, 18, sidx < (int)len ? C_DIM : C_LINE);
        }
        if (is_held) {
            outline(x - 1, y - 1, 38, 20, FL_WHITE);
            outline(x, y, 36, 18, FL_WHITE);
        }
    }

    int ref_s = held_step >= 0 ? (int)held_step : (int)step_page * 16;
    const step_t *st = &pat.steps[sel_bus][ref_s];
    uint8_t cond = step_get_cond(st);
    uint8_t raw_mic = st->cond_micro >> 4;
    if (raw_mic >= (uint8_t)N_MICRO) raw_mic = 7u;
    uint8_t rtrg = (st->flags & SF_RETRIG_MASK) >> SF_RETRIG_SHIFT;
    (void)v1;
    v2[0] = (char)('1' + rtrg); v2[1] = 'x'; v2[2] = 0;
    itoa_dec(st->vel, v3);
    uint16_t hc = held_step >= 0 ? FL_YELLOW : FL_ORANGE;
    draw_dial(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)cond_to_ui_pos(cond) / (float)(N_COND - 1), 0, "PROB",   COND_NAMES[cond],     hc);
    draw_dial(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)raw_mic / (float)(N_MICRO - 1),            1, "MICRO",  MICRO_NAMES[raw_mic], hc);
    draw_dial(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)rtrg / 3.0f,                0, "RETRIG", v2,               hc);
    draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, (float)st->vel / 127.0f,           0, "VEL",    v3,               hc);
}

/* SEQ button -> Sequencer screen (EUCLID / STEP):
 *   EUCLID: live AA circular Euclidean polygon + accent ring + playhead spoke; K1..K4 = PULSES/ROTATE/ACCENT/PROB
 *   STEP  : 8-track polyrhythmic length overview; K1..K4 = LENGTH/TEMPO/SWING/PAGE */
static void draw_screen_seq(void)
{
    char badge[6], rtxt[12], vka[8], vks[8], v0[8], v1[8], v2[8], v3[8];
    int t;
    if (sel_bus < N_TRACKS) { badge[0] = 'T'; badge[1] = (char)('1' + sel_bus); badge[2] = 0; }
    else if (sel_bus == BUS_FX1) str_set(badge, "FX1");
    else if (sel_bus == BUS_FX2) str_set(badge, "FX2");
    else str_set(badge, "MST");

    uint8_t len = active_lane_len(sel_bus);
    uint8_t npages = (uint8_t)(((len > 0u ? len : 1u) + 15u) >> 4);
    uint8_t div = sel_bus < N_TRACKS ? pat.trk[sel_bus].clk_div : DIV_1_1;
    uint8_t sm  = sel_bus < N_TRACKS ? pat.trk[sel_bus].seq_mode : SEQM_STEP;
    int is_euc  = (sel_bus < N_TRACKS && sm == SEQM_EUCLID);

    if (is_euc) {
        const track_cfg_t *tc = &pat.trk[sel_bus];
        uint8_t pul = tc->euc_pulses > len ? len : tc->euc_pulses;
        char lb[6];
        itoa_dec(pul, rtxt);
        str_append(rtxt, "/");
        itoa_dec(len, lb);
        str_append(rtxt, lb);
    } else {
        fmt_u_suf(len, " ST", rtxt);
    }
    draw_header(badge, SEQM_NAMES[sm < N_SEQM ? sm : SEQM_STEP], rtxt, FL_YELLOW);

    str_set(vka, DIV_NAMES[div < N_DIV ? div : DIV_1_1]);
    itoa_dec(len, vks);
    draw_side_knobs("DIV", vka, (float)div / (float)(N_DIV - 1), 0, FL_ORANGE, LD_NONE,
                    "LEN", vks, (float)(len - 1u) / 127.0f, 0, FL_ORANGE, LD_NONE);

    if (is_euc) {
        const track_cfg_t *tc = &pat.trk[sel_bus];
        uint8_t pul = tc->euc_pulses > len ? len : tc->euc_pulses;
        uint8_t rot = len > 0u ? (uint8_t)(tc->euc_rot % len) : 0u;
        uint8_t acc = tc->euc_accent > pul ? pul : tc->euc_accent;
        const float cx = 149.0f, cy = 96.0f, rad = 52.0f;
        uint8_t cur_s = trk_step[sel_bus] % len;
        uint8_t cur_prev = cur_s > 0u ? (uint8_t)(cur_s - 1u) : (uint8_t)(len - 1u);
        int i;

        /* 1. Outer reference ring & 12-o'clock step-1 origin tick */
        {
            enum { RING_N = 48 };
            float px = cx, py = cy - rad;
            for (i = 1; i <= RING_N; i++) {
                float a = -FM_PI * 0.5f + (float)i * (FM_TWO_PI / (float)RING_N);
                float nx = cx + fm_cosf(a) * rad;
                float ny = cy + fm_sinf(a) * rad;
                cv_line_aa_clip(px, py, nx, ny, C_LINE, 1, 26, 174);
                px = nx; py = ny;
            }
            cv_line((int32_t)cx, (int32_t)(cy - rad) - 5, (int32_t)cx, (int32_t)(cy - rad) - 2, C_GRAY);
        }

        /* 2. Euclidean inscribed polygon chords (orange) & nested accent chords (dim yellow) */
        {
            float fx = 0.0f, fy = 0.0f, lx = 0.0f, ly = 0.0f;
            float afx = 0.0f, afy = 0.0f, alx = 0.0f, aly = 0.0f;
            int n_hit = 0, n_acc = 0;
            for (i = 0; i < (int)len; i++) {
                if (!euclid_step_on((uint8_t)i, len, pul, rot)) continue;
                float a = -FM_PI * 0.5f + (float)i * (FM_TWO_PI / (float)len);
                float nx = cx + fm_cosf(a) * rad;
                float ny = cy + fm_sinf(a) * rad;
                if (n_hit == 0) { fx = nx; fy = ny; }
                else cv_line_aa_clip(lx, ly, nx, ny, FL_ORANGE, 1, 26, 174);
                lx = nx; ly = ny;
                n_hit++;
                if (acc > 0u && euclid_step_accent(tc, (uint8_t)i)) {
                    if (n_acc == 0) { afx = nx; afy = ny; }
                    else cv_line_aa_clip(alx, aly, nx, ny, FL_YELLOW_DIM, 1, 26, 174);
                    alx = nx; aly = ny;
                    n_acc++;
                }
            }
            if (n_hit >= 2) cv_line_aa_clip(lx, ly, fx, fy, FL_ORANGE, 1, 26, 174);
            else if (n_hit == 1) cv_line_aa_clip(cx, cy, fx, fy, FL_ORANGE_DIM, 1, 26, 174);
            if (n_acc >= 3) cv_line_aa_clip(alx, aly, afx, afy, FL_YELLOW_DIM, 1, 26, 174);
        }

        /* 3. Live playhead radial spoke while playing */
        if (seq_running) {
            float a = -FM_PI * 0.5f + (float)cur_prev * (FM_TWO_PI / (float)len);
            float hx = cx + fm_cosf(a) * rad;
            float hy = cy + fm_sinf(a) * rad;
            int hit_now = euclid_step_on(cur_prev, len, pul, rot);
            cv_line_aa_clip(cx, cy, hx, hy, hit_now ? FL_YELLOW : C_GRAY, 1, 26, 174);
        }

        /* 4. Step nodes around the circumference (rest dots, orange hits, yellow-framed accents, playhead flash) */
        for (i = 0; i < (int)len; i++) {
            float a = -FM_PI * 0.5f + (float)i * (FM_TWO_PI / (float)len);
            int32_t sx = (int32_t)(cx + fm_cosf(a) * rad + 0.5f);
            int32_t sy = (int32_t)(cy + fm_sinf(a) * rad + 0.5f);
            int hit = euclid_step_on((uint8_t)i, len, pul, rot);
            int is_cur = seq_running && (i == (int)cur_prev);
            if (is_cur) {
                cv_rect(sx - 3, sy - 3, 7, 7, hit ? FL_WHITE : FL_YELLOW);
            } else if (hit) {
                int is_acc = (acc > 0u) && euclid_step_accent(tc, (uint8_t)i);
                int has_pl = plock_step_has(&pat, sel_bus, (uint8_t)i);
                if (is_acc) {
                    cv_rect(sx - 3, sy - 3, 7, 7, FL_YELLOW);
                    cv_rect(sx - 1, sy - 1, 3, 3, has_pl ? C_BLACK : FL_ORANGE);
                } else {
                    cv_rect(sx - 2, sy - 2, 5, 5, FL_ORANGE);
                    if (has_pl) cv_rect(sx - 1, sy - 1, 3, 3, C_BLACK);
                }
            } else if (len <= 32u || (i & 1) == 0) {
                cv_rect(sx - 1, sy - 1, 2, 2, C_DIM);
            }
        }
        cv_rect((int32_t)cx - 1, (int32_t)cy - 1, 3, 3, C_GRAY);

        itoa_dec(pul, v0);
        if (rot == 0u) str_set(v1, "0"); else fmt_signed((int32_t)rot, "", v1);
        if (acc == 0u) str_set(v2, "OFF"); else itoa_dec(acc, v2);
        fmt_u_suf(tc->euc_prob, "%", v3);
        draw_dial(KNOB_COL(0), KNOB_Y, KNOB_RAD, len > 0u ? (float)pul / (float)len : 0.0f, 0, "PULSES", v0, FL_ORANGE);
        draw_dial(KNOB_COL(1), KNOB_Y, KNOB_RAD, len > 1u ? (float)rot / (float)(len - 1u) : 0.0f, 0, "ROTATE", v1, FL_ORANGE);
        draw_dial(KNOB_COL(2), KNOB_Y, KNOB_RAD, pul > 0u ? (float)acc / (float)pul : 0.0f, 0, "ACCENT", v2, acc ? FL_YELLOW : FL_ORANGE);
        draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, (float)tc->euc_prob * 0.01f, 0, "PROB", v3, FL_ORANGE);
        return;
    }

    /* Right viewport: 8-track polyrhythmic length & live playhead overview (x=68..232) */
    for (t = 0; t < N_TRACKS; t++) {
        int32_t y = 38 + t * 15;
        int is_sel = (t == (int)sel_bus);
        uint8_t tl = pat.trk[t].seq_len;
        if (tl < 1u) tl = 1u;
        int32_t bw = ((int32_t)tl * 138) / 64;
        if (bw > 138) bw = 138;
        if (bw < 6) bw = 6;
        char tb[4];
        tb[0] = '1' + (char)t; tb[1] = 0;
        cv_text(68, y, &FONT_T, tb, is_sel ? FL_ORANGE : C_DIM);
        cv_rect(80, y + 2, 138, 8, C_LINE);
        cv_rect(80, y + 2, bw, 8, is_sel ? FL_ORANGE : FL_ORANGE_DIM);
        if (seq_running) {
            uint8_t st = trk_step[t] % tl;
            int32_t px = 80 + ((int32_t)st * bw) / (int32_t)tl;
            cv_rect(px, y + 1, 3, 10, FL_YELLOW);
        }
        itoa_dec(tl, tb);
        cv_text(234 - text_w(&FONT_T, tb), y, &FONT_T, tb, is_sel ? FL_WHITE : C_GRAY);
    }

    itoa_dec(len, v0);
    itoa_dec((int32_t)glo.tempo_bpm, v1);
    fmt_u_suf(glo.swing, "%", v2);
    v3[0] = (char)('1' + step_page); v3[1] = '/'; v3[2] = (char)('0' + npages); v3[3] = 0;
    draw_dial(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)(len - 1u) / 127.0f, 0, "LENGTH", v0, FL_ORANGE);
    draw_dial(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)(glo.tempo_bpm - 20) / 280.0f, 0, "TEMPO", v1, FL_ORANGE);
    draw_dial(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)(glo.swing - 50) / 25.0f, 0, "SWING", v2, FL_ORANGE);
    draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, npages > 1u ? (float)step_page / (float)(npages - 1u) : 0.0f, 0, "PAGE", v3, FL_ORANGE);
}

static void draw_screen_fx(void)
{
    char vka[16], vks[16], v[4][16];
    int i;
    if (sel_bus == BUS_MASTER) {
        draw_header("MST", MDRV_NAMES[pat.fx.mst_drv_type], pat.fx.mst_bypass ? "BYP" : 0, FL_YELLOW);

        int32_t dv  = knob_val_u8(BUS_MASTER, PL_MST_DRIVE,  pat.fx.mst_drive);
        int32_t thr = knob_val_u8(BUS_MASTER, PL_MST_THRESH, pat.fx.mst_thresh);
        int32_t rl  = knob_val_u8(BUS_MASTER, PL_MST_REL,    pat.fx.mst_rel);
        int32_t mx  = knob_val_u8(BUS_MASTER, PL_MST_MIX,    pat.fx.mst_mix);
        str_set(vka, pat.fx.mst_bypass ? "BYP" : "ON");
        str_set(vks, SC_NAMES[pat.fx.mst_sc_src]);
        draw_side_knobs("BUS", vka, pat.fx.mst_bypass ? 0.0f : 1.0f, 0, pat.fx.mst_bypass ? C_DIM : FL_ORANGE, LD_NONE,
                        "SC SRC", vks, (float)pat.fx.mst_sc_src / (float)(N_SC - 1), 0,
                        pat.fx.mst_sc_src != SC_OFF ? FL_YELLOW : FL_ORANGE, LD_NONE);

        /* Compact right viewport (x=66..234): Drive curve (left) + Sidechain comp + GR meter (right) */
        int32_t bcx = 104, bcy = 98;
        int byp = pat.fx.mst_bypass != 0u;
        cv_line(68, bcy, 140, bcy, C_LINE);
        cv_line(bcx, 60, bcx, 136, C_LINE);
        float drv01 = byp ? 0.0f : (float)dv * 0.01f;
        float gain = 1.0f + drv01 * drv01 * 4.5f;
        {
            int32_t px = 68, py = 132;
            uint16_t c_drv = byp ? C_DIM : FL_ORANGE;
            for (i = 0; i <= 24; i++) {
                float x = -1.0f + 2.0f * (float)i / 24.0f;
                float y;
                if (byp) {
                    y = x;
                } else {
                    float s = x * gain;
                    y = (s > 3.0f ? 1.0f : (s < -3.0f ? -1.0f : s * (27.0f + s * s) / (27.0f + 9.0f * s * s)));
                }
                int32_t sx = bcx + (int32_t)(x * 34.0f);
                int32_t sy = bcy - (int32_t)(y * 34.0f);
                if (i > 0) cv_line(px, py, sx, sy, c_drv);
                px = sx; py = sy;
            }
            float op = g_fviz.mst_in_peak > 0.05f ? g_fviz.mst_in_peak : 0.45f;
            if (op > 1.0f) op = 1.0f;
            float oy = op;
            if (!byp) {
                float s = op * gain;
                oy = s * (27.0f + s * s) / (27.0f + 9.0f * s * s);
            }
            cv_rect(bcx + (int32_t)(op * 34.0f) - 2, bcy - (int32_t)(oy * 34.0f) - 2, 5, 5, byp ? C_DIM : FL_YELLOW);
        }
        int32_t rx0 = 150, ry0 = 60, rs = 68;
        cv_line(rx0, ry0 + rs, rx0 + rs, ry0, C_DIM);
        float kpos = 1.0f - (float)thr * 0.0085f;
        int32_t kx = rx0 + (int32_t)(kpos * (float)rs);
        int32_t ky = ry0 + rs - (int32_t)(kpos * (float)rs);
        int32_t ey = ky - (int32_t)((1.0f - kpos) * (float)rs * 0.22f);
        if (!byp) {
            cv_line(rx0, ry0 + rs, kx, ky, FL_ORANGE);
            cv_line(kx, ky, rx0 + rs, ey, FL_YELLOW);
            cv_rect(kx - 2, ky - 2, 5, 5, FL_WHITE);
        }
        outline(224, 60, 8, 68, C_DIM);
        if (!byp) {
            int32_t grh = (int32_t)(g_fviz.gr_norm * 64.0f);
            if (grh > 64) grh = 64;
            if (grh > 0) cv_rect(226, 62, 4, grh, FL_YELLOW);
        }

        uint16_t c0 = knob_col_for(BUS_MASTER, PL_MST_DRIVE);
        uint16_t c1 = knob_col_for(BUS_MASTER, PL_MST_THRESH);
        uint16_t c2 = knob_col_for(BUS_MASTER, PL_MST_REL);
        uint16_t c3 = knob_col_for(BUS_MASTER, PL_MST_MIX);
        if (byp) {
            if (c0 == FL_ORANGE) c0 = C_DIM;
            if (c1 == FL_ORANGE) c1 = C_DIM;
            if (c2 == FL_ORANGE) c2 = C_DIM;
            if (c3 == FL_ORANGE) c3 = C_DIM;
        }
        fmt_u_suf(dv, "%", v[0]);
        fmt_signed(-(thr * 36 / 100), "dB", v[1]);
        fmt_u_suf(25 + rl * 4, "ms", v[2]);
        fmt_u_suf(mx, "%", v[3]);
        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)dv  * 0.01f, 0, "DRIVE",  v[0], c0, LD_MST_DRV);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)thr * 0.01f, 0, "THRESH", v[1], c1, LD_MST_THR);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)rl  * 0.01f, 0, "REL",    v[2], c2, LD_NONE);
        draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD, (float)mx  * 0.01f, 0, "MIX",    v[3], c3, LD_MST_MIX);
        return;
    }

    if (sel_bus == BUS_FX2) {
        float dec  = (float)knob_val_u8(BUS_FX2, PL_FX2_K1, pat.fx.fx2_k[0]) * 0.01f;
        float lo   = (float)knob_val_u8(BUS_FX2, PL_FX2_K2, pat.fx.fx2_k[1]) * 0.01f;
        float hi   = (float)knob_val_u8(BUS_FX2, PL_FX2_K3, pat.fx.fx2_k[2]) * 0.01f;
        float diff = (float)knob_val_u8(BUS_FX2, PL_FX2_K4, pat.fx.fx2_k[3]) * 0.01f;
        float wid  = (float)pat.fx.fx2_width * 0.01f;
        float mix  = pat.fx.fx2_muted ? 0.0f : (float)pat.fx.fx2_ret * 0.01f;
        fx_viz_tick_phases();
        draw_fx_reverb_fl(dec, lo, hi, diff, wid, mix, g_fviz.fx2_env_in, g_fviz.fx2_env);
        draw_header("FX2", FXB_NAMES[pat.fx.fx2_algo], pat.fx.fx2_muted ? "MUTED" : 0, FL_YELLOW);
        fmt_fx_width_fl(vka, 1, wid);
        fmt_u_suf(pat.fx.fx2_ret, "%", vks);
        draw_side_knobs("WIDTH", vka, wid, 0, FL_ORANGE, LD_FX2_WID,
                        "RET",   vks, (float)pat.fx.fx2_ret * 0.01f, 0, FL_ORANGE, LD_FX2_RET);

        /* Exact Crescent draw_reverb_knobs: DECAY (ms/s/INF), LO DAMP (OFF/HP Hz), HI DAMP (OPEN/LP Hz), DIFFUSE */
        if (dec >= 0.98f) str_set(v[0], "INF");
        else fmt_time_fl(v[0], 0.4f * fm_exp2f(dec * 5.0f));
        if (lo < 0.02f) str_set(v[1], "OFF");
        else fmt_filter_hz_fl(v[1], 1, 10.0f * fm_exp2f(7.0f * lo));
        if (hi < 0.02f) str_set(v[2], "OPEN");
        else fmt_filter_hz_fl(v[2], 0, 16000.0f * fm_exp2f(-hi * 2.8f));
        str_set(v[3], diff < 0.25f ? "SPARSE" : (diff < 0.55f ? "ROOM" : (diff < 0.80f ? "HALL" : "CLOUD")));

        draw_dial_lfo(KNOB_COL(0), KNOB_Y, KNOB_RAD, dec,  0, "DECAY",   v[0], knob_col_for(BUS_FX2, PL_FX2_K1), LD_FX2_DEC);
        draw_dial_lfo(KNOB_COL(1), KNOB_Y, KNOB_RAD, lo,   0, "LO DAMP", v[1], knob_col_for(BUS_FX2, PL_FX2_K2), LD_FX2_LO);
        draw_dial_lfo(KNOB_COL(2), KNOB_Y, KNOB_RAD, hi,   0, "HI DAMP", v[2], knob_col_for(BUS_FX2, PL_FX2_K3), LD_FX2_HI);
        draw_dial_lfo(KNOB_COL(3), KNOB_Y, KNOB_RAD, diff, 0, "DIFFUSE", v[3], knob_col_for(BUS_FX2, PL_FX2_K4), LD_FX2_DIF);
        return;
    }

    /* BUS_FX1 (Send A): exact Crescent FX1 visuals, labels, units & Page 2 */
    static const uint8_t SAP_ALPHA_TO_VIZ[N_SAP_SUB] = { SAP_BURL, SAP_CONE, SAP_LATEX, SAP_SLICE, SAP_WOUND };
    static const char *const CLD_SHORT[N_CLD_SUB] = { "GRAN", "LOOP", "STR" };
    uint8_t algo = pat.fx.fx1_algo < N_FXA ? pat.fx.fx1_algo : FXA_TAPE_DLY;
    int has_p2 = (algo == FXA_TAPE_DLY || algo == FXA_BEADY || algo == FXA_CLOUDY || algo == FXA_TRYAD);
    int on_p2 = has_p2 && (fx1_page != 0u);
    float k0 = (float)knob_val_u8(BUS_FX1, PL_FX1_K1, pat.fx.fx1_k[0]) * 0.01f;
    float k1 = (float)knob_val_u8(BUS_FX1, PL_FX1_K2, pat.fx.fx1_k[1]) * 0.01f;
    float k2 = (float)knob_val_u8(BUS_FX1, PL_FX1_K3, pat.fx.fx1_k[2]) * 0.01f;
    float k3 = (float)knob_val_u8(BUS_FX1, PL_FX1_K4, pat.fx.fx1_k[3]) * 0.01f;
    float ret_a = pat.fx.fx1_muted ? 0.0f : (float)pat.fx.fx1_ret * 0.01f;
    fx_viz_tick_phases();
    {
        if (algo == FXA_TAPE_DLY) {
            draw_fx_tape_delay_fl(k0, k1, (float)pat.fx.fx1_tone * 0.01f, k3, k2,
                                  glo.tempo_bpm, g_fviz.fx1_env_in, g_fviz.fx1_env);
        } else if (algo == FXA_PING_PONG) {
            draw_fx_pingpong_fl(k0, k1, k3, k2, glo.tempo_bpm, g_fviz.fx1_env);
        } else if (algo == FXA_BEADY) {
            draw_fx_beads_fl(k0, k1, k2, (float)pat.fx.fx1_p2[1] * 0.01f, ret_a,
                             g_fviz.fx1_env_in, g_fviz.fx1_env);
        } else if (algo == FXA_CLOUDY) {
            uint8_t cs = pat.fx.fx1_sub % N_CLD_SUB;
            if (cs == CLD_SUB_GRAN)
                draw_fx_beads_fl(k0, k1, k2, k3, ret_a, g_fviz.fx1_env_in, g_fviz.fx1_env);
            else if (cs == CLD_SUB_LOOP)
                draw_fx_cloudy_loop_fl(k0, k1, k3, k2, g_fviz.fx1_env_in, g_fviz.fx1_env);
            else
                draw_fx_cloudy_stretch_fl(k0, k1, k3, g_fviz.fx1_env_in, g_fviz.fx1_env);
        } else if (algo == FXA_TRYAD) {
            float env = fm_clampf(g_fviz.fx1_env * 4.5f, 0.0f, 1.0f);
            float cyc = (pat.fx.fx1_p2[0] >= 50u) ? 0.90f : 0.22f;
            (void)pv_begin_frame(0, 0, 0);
            draw_tryad_viz(k0, k1, k2, k3, cyc, (float)pat.fx.fx1_sub * 0.01f, env, 1);
        } else {
            uint8_t sm = SAP_ALPHA_TO_VIZ[pat.fx.fx1_sub % N_SAP_SUB];
            float hit = fm_clampf((g_fviz.fx1_env + g_fviz.fx1_env_in) * 3.5f, 0.0f, 1.0f);
            float t = fx_wet_phase[0] + fx_in_phase[0] * 0.35f;
            const sap_state_t *sap = (const sap_state_t *)fx_sap_state_ptr();
            draw_sap_viz(sm, sap, t, k0, k1, k2, k3, hit);
        }
    }

    {
        const char *hdr_r = pat.fx.fx1_muted ? "MUTED" : (has_p2 ? (on_p2 ? "2/2" : "1/2") : 0);
        uint16_t hdr_col = (pat.fx.fx1_muted || on_p2) ? FL_YELLOW : C_GRAY;
        draw_header("FX1", FXA_NAMES[algo], hdr_r, hdr_col);
    }

    const char *ka_lbl = "SUB";
    float ka_v = 0.0f;
    uint8_t fx1_ka_ld = LD_NONE;
    if (algo == FXA_SAP) {
        ka_lbl = "MODE";
        str_set(vka, SAP_SUB_NAMES[pat.fx.fx1_sub % N_SAP_SUB]);
        ka_v = (float)(pat.fx.fx1_sub % N_SAP_SUB) * 0.25f;
    } else if (algo == FXA_TRYAD) {
        ka_lbl = "MORPH";
        str_set(vka, tryad_morph_label((float)pat.fx.fx1_sub * 0.01f));
        ka_v = (float)pat.fx.fx1_sub * 0.01f;
        fx1_ka_ld = LD_FX1_KA;
    } else if (algo == FXA_CLOUDY) {
        ka_lbl = "MODE";
        str_set(vka, CLD_SHORT[pat.fx.fx1_sub % N_CLD_SUB]);
        ka_v = (float)(pat.fx.fx1_sub % N_CLD_SUB) / (float)(N_CLD_SUB - 1u);
    } else if (algo == FXA_BEADY) {
        ka_lbl = "QUAL";
        str_set(vka, BEADY_QUAL_NAMES[pat.fx.fx1_sub % N_BEADY_QUAL]);
        ka_v = (float)(pat.fx.fx1_sub % N_BEADY_QUAL) / (float)(N_BEADY_QUAL - 1u);
    } else if (algo == FXA_TAPE_DLY) {
        ka_lbl = "TONE";
        ka_v = (float)pat.fx.fx1_tone * 0.01f;
        fmt_tape_tone_fl(vka, ka_v);
        fx1_ka_ld = LD_FX1_KA;
    } else {
        ka_lbl = "BUS";
        str_set(vka, pat.fx.fx1_muted ? "MUTE" : "ON");
        ka_v = pat.fx.fx1_muted ? 0.0f : 1.0f;
    }
    fmt_u_suf(pat.fx.fx1_ret, "%", vks);
    draw_side_knobs(ka_lbl, vka, ka_v, 0, FL_ORANGE, fx1_ka_ld,
                    "RET", vks, (float)pat.fx.fx1_ret * 0.01f, 0, FL_ORANGE, LD_FX1_RET);

    /* Exact Crescent per-algorithm K1..K4 labels, units, and bipolarity */
    static const char *const L_TAPE1[4]   = { "TIME",     "FEEDBACK", "WEAR",    "DRIVE"   };
    static const char *const L_TAPE2[4]   = { "SPEED",    "WIDTH",    "FREEZE",  "TONE"    };
    static const char *const L_PP[4]      = { "TIME",     "FEEDBACK", "WIDTH",   "TONE"    };
    static const char *const L_BD1[4]     = { "TIME",     "SIZE",     "DENSITY", "SHAPE"   };
    static const char *const L_BD2[4]     = { "PITCH",    "FEEDBACK", "RND",     "FREEZE"  };
    static const char *const L_CL_GR[4]   = { "POSITION", "SIZE",     "DENSITY", "TEXTURE" };
    static const char *const L_CL_LP[4]   = { "TIME",     "SIZE",     "FEEDBACK","TEXTURE" };
    static const char *const L_CL_ST[4]   = { "POSITION", "SIZE",     "FEEDBACK","TEXTURE" };
    static const char *const L_CL2[4]     = { "PITCH",    "SMEAR",    "STEREO",  "FREEZE"  };
    static const char *const L_TRY1[4]    = { "COUPLE",   "DRIVE",    "RATIO",   "FILTER"  };
    static const char *const L_TRY2[4]    = { "CYCLE",    "",         "",        ""        };
    static const char *const BD_DIV[6]    = { "1/4", "1/3", "1/2", "2/3", "3/4", "1:1" };
    int bd_delay = (!on_p2 && algo == FXA_BEADY && k1 >= FX_BEADS_DELAY_K);
    int cl_frz   = (algo == FXA_CLOUDY && pat.fx.fx1_p2[3] >= 50u);

    for (i = 0; i < 4; i++) {
        const char *klbl = "";
        int32_t kv = on_p2 ? (int32_t)pat.fx.fx1_p2[i] : knob_val_u8(BUS_FX1, (uint8_t)(PL_FX1_K1 + i), pat.fx.fx1_k[i]);
        float fv = (float)kv * 0.01f;
        int bip = 0;
        uint16_t col = on_p2 ? FL_ORANGE : knob_col_for(BUS_FX1, (uint8_t)(PL_FX1_K1 + i));

        if (algo == FXA_TAPE_DLY) klbl = on_p2 ? L_TAPE2[i] : L_TAPE1[i];
        else if (algo == FXA_PING_PONG) klbl = L_PP[i];
        else if (algo == FXA_BEADY) klbl = on_p2 ? L_BD2[i] : L_BD1[i];
        else if (algo == FXA_CLOUDY) {
            uint8_t cs = pat.fx.fx1_sub % N_CLD_SUB;
            if (on_p2) klbl = L_CL2[i];
            else if (cs == CLD_SUB_GRAN) klbl = L_CL_GR[i];
            else if (cs == CLD_SUB_LOOP) klbl = (cl_frz && i == 0) ? "START" : ((cl_frz && i == 1) ? "LENGTH" : L_CL_LP[i]);
            else klbl = L_CL_ST[i];
        } else if (algo == FXA_TRYAD) klbl = on_p2 ? L_TRY2[i] : L_TRY1[i];
        else klbl = sap_k_label(pat.fx.fx1_sub, i);

        if (klbl[0] == 0) continue;

        if (!on_p2 && algo == FXA_TAPE_DLY) {
            if (i == 0) {
                bip = 1;
                if (fx_hybrid_is_sync(fv)) str_set(v[i], fx_hybrid_sync_name(fv));
                else fmt_time_fl(v[i], fx_hybrid_time_s(fv, (float)glo.tempo_bpm, 0.025f, 1.000f));
            } else if (i == 1) {
                fmt_u_suf((int32_t)(fv * 110.0f + 0.5f), "%", v[i]);
            } else if (i == 3) {
                int32_t db = (int32_t)(6.0206f * fm_log2f(fx_td_drive(fv)) + 0.5f);
                if (db > 0) fmt_signed(db, "dB", v[i]);
                else str_set(v[i], "0dB");
            } else {
                fmt_u_suf(kv, "%", v[i]);
            }
        } else if (!on_p2 && algo == FXA_PING_PONG) {
            if (i == 0) {
                bip = 1;
                if (fx_hybrid_is_sync(fv)) str_set(v[i], fx_hybrid_sync_name(fv));
                else fmt_time_fl(v[i], fx_hybrid_time_s(fv, (float)glo.tempo_bpm, 0.010f, 0.544f));
            } else if (i == 2) {
                fmt_fx_width_fl(v[i], 0, fv);
            } else if (i == 3) {
                if (fv >= 0.96f) str_set(v[i], "OPEN");
                else {
                    float c = 0.06f + 0.94f * fv * fv;
                    fmt_filter_hz_fl(v[i], 0, 7018.7f * c / fm_sqrtf(1.0f - c));
                }
            } else {
                fmt_u_suf(kv, "%", v[i]);
            }
        } else if (!on_p2 && algo == FXA_BEADY) {
            if (i == 0) {
                bip = 1;
                if (fx_hybrid_is_sync(fv)) str_set(v[i], fx_hybrid_sync_name(fv));
                else fmt_time_fl(v[i], fx_hybrid_time_s(fv, (float)glo.tempo_bpm, 0.010f,
                                                        fx_beads_max_s(pat.fx.fx1_sub % N_BEADY_QUAL)));
            } else if (i == 1) {
                if (bd_delay) {
                    str_set(v[i], "DELAY");
                } else {
                    int rev = 0;
                    float ss = fx_beads_size_s(fv, &rev);
                    if (rev) {
                        char ts[12];
                        fmt_time_fl(ts, ss);
                        str_set(v[i], "R "); str_append(v[i], ts);
                    } else {
                        fmt_time_fl(v[i], ss);
                    }
                }
            } else if (i == 2) {
                if (bd_delay) {
                    if (fv < 0.47f) {
                        int di = (int)(fv * (6.0f / 0.47f));
                        if (di < 0) di = 0; else if (di > 5) di = 5;
                        klbl = "DIV"; str_set(v[i], BD_DIV[di]);
                    } else if (fv > 0.53f) {
                        klbl = "SPREAD";
                        str_set(v[i], "W ");
                        fmt_u_suf((int32_t)((fv - 0.53f) * (100.0f / 0.47f) + 0.5f), "%", v[i] + 2);
                    } else {
                        klbl = "DIV"; str_set(v[i], "1:1");
                    }
                } else {
                    bip = 1;
                    fmt_density_fl(v[i], fv);
                }
            } else {
                if (bd_delay) {
                    if (fv < 0.12f) str_set(v[i], "FLAT");
                    else { str_set(v[i], "TAP "); fmt_u_suf(kv, "%", v[i] + 4); }
                } else {
                    str_set(v[i], fv < 0.20f ? "SQR" : (fv < 0.48f ? "DECAY" : (fv < 0.78f ? "BELL" : "SWELL")));
                }
            }
        } else if (!on_p2 && algo == FXA_CLOUDY) {
            uint8_t cs = pat.fx.fx1_sub % N_CLD_SUB;
            if (cs == CLD_SUB_GRAN) {
                float max_s = fx_beads_max_s(BEADY_QUAL_COLD);
                if (i == 0) fmt_time_fl(v[i], 0.002f + fv * (max_s - 0.004f));
                else if (i == 1) fmt_time_fl(v[i], fx_cloud_size_s(fv));
                else if (i == 2) { bip = 1; fmt_density_fl(v[i], fv); }
                else {
                    if (fv > 0.75f) {
                        itoa_dec((int32_t)((fv - 0.75f) * 400.0f + 0.5f), v[i]);
                        str_append(v[i], "% DIFF");
                    } else if (fv < 0.18f) str_set(v[i], "SQR");
                    else if (fv < 0.46f) str_set(v[i], "DECAY");
                    else if (fv < 0.66f) str_set(v[i], "SOFT");
                    else str_set(v[i], "BELL");
                }
            } else if (cs == CLD_SUB_LOOP) {
                float max_s = cloudy_fx_loop_max_s(fx_cloudy_buf_ptr());
                if (i == 0) {
                    if (cl_frz) fmt_time_fl(v[i], fv * max_s);
                    else {
                        bip = 1;
                        if (fx_hybrid_is_sync(fv)) str_set(v[i], fx_hybrid_sync_name(fv));
                        else fmt_time_fl(v[i], fx_hybrid_time_s(fv, (float)glo.tempo_bpm, 0.015f, max_s));
                    }
                } else if (i == 1) {
                    fmt_time_fl(v[i], (0.01f + 0.99f * fv * fv * fv) * max_s);
                } else if (i == 3) {
                    fmt_cloudy_tex_fl(v[i], fv);
                } else {
                    fmt_u_suf(kv, "%", v[i]);
                }
            } else { /* CLD_SUB_STRETCH */
                if (i == 0) fmt_time_fl(v[i], fv * (41800.0f / 44100.0f));
                else if (i == 1) fmt_time_fl(v[i], 0.008f + fv * fv * 0.085f);
                else if (i == 3) fmt_cloudy_tex_fl(v[i], fv);
                else fmt_u_suf(kv, "%", v[i]);
            }
        } else if (!on_p2 && algo == FXA_SAP) {
            uint8_t sm = SAP_ALPHA_TO_VIZ[pat.fx.fx1_sub % N_SAP_SUB];
            if (sm == SAP_LATEX) {
                if (i == 0) fmt_dec1_fl(v[i], sap_latex_ms(fv), "ms");
                else if (i == 2) { bip = 1; fmt_signed((kv - 50) * 2, "%", v[i]); }
                else fmt_u_suf(kv, "%", v[i]);
            } else if (sm == SAP_WOUND) {
                if (i == 0) fmt_hz_short_fl(v[i], sap_wound_hz(fv));
                else if (i == 2) { bip = 1; fmt_signed((kv - 50) * 2, "%", v[i]); }
                else if (i == 3) fmt_hz_dec1_fl(v[i], sap_wound_rate_hz(fv));
                else fmt_u_suf(kv, "%", v[i]);
            } else if (sm == SAP_CONE) {
                if (i == 0) fmt_hz_dec1_fl(v[i], sap_cone_hz(fv));
                else if (i == 2) { bip = 1; fmt_signed((kv - 50) * 2, "%", v[i]); }
                else if (i == 3) str_set(v[i], fv > 0.58f ? "S&H -FB" : "SIN +FB");
                else fmt_u_suf(kv, "%", v[i]);
            } else if (sm == SAP_SLICE) {
                if (i == 0) fmt_dec1_fl(v[i], sap_slice_speed(fv), "x");
                else if (i == 1) fmt_dec1_fl(v[i], sap_slice_ms(fv), "ms");
                else fmt_u_suf(kv, "%", v[i]);
            } else { /* SAP_BURL */
                if (i == 0) {
                    float sh = sap_burl_shift_hz(fv);
                    bip = 1;
                    if (fm_fabsf(sh) < 9.95f) {
                        v[i][0] = sh > 0.05f ? '+' : 0;
                        fmt_dec1_fl(v[i] + (v[i][0] ? 1 : 0), sh, "Hz");
                    } else {
                        int32_t hzi = (int32_t)fm_floorf(sh + (sh >= 0.0f ? 0.5f : -0.5f));
                        fmt_signed(hzi, "Hz", v[i]);
                    }
                } else if (i == 1 || i == 3) {
                    bip = 1;
                    fmt_signed((kv - 50) * 2, "%", v[i]);
                } else {
                    str_set(v[i], fv < 0.5f ? "FOLD " : "X-RM ");
                    fmt_u_suf((int32_t)((fv < 0.5f ? fv : (fv - 0.5f)) * 200.0f + 0.5f), "%", v[i] + 5);
                }
            }
        } else if (!on_p2 && algo == FXA_TRYAD) {
            if (i == 0) str_set(v[i], tryad_couple_label(fv));
            else if (i == 1) str_set(v[i], tryad_drive_label(fv));
            else if (i == 2) str_set(v[i], tryad_ratio_label(fv));
            else str_set(v[i], tryad_filter_label(fv));
        } else if (on_p2 && ((algo == FXA_TAPE_DLY && i == 2) ||
                             ((algo == FXA_BEADY || algo == FXA_CLOUDY) && i == 3))) {
            str_set(v[i], kv >= 50 ? "ON" : "OFF");
        } else if (on_p2 && algo == FXA_TRYAD && i == 0) {
            str_set(v[i], kv >= 50 ? "HOLD" : "OFF");
        } else if (on_p2 && i == 0 && (algo == FXA_TAPE_DLY || algo == FXA_BEADY || algo == FXA_CLOUDY)) {
            float st = (kv >= 48 && kv <= 52) ? 0.0f : (((float)kv - 50.0f) * 0.48f);
            bip = 1;
            fmt_st_ex_fl(v[i], st, "0 ST", " C", " ST");
        } else if (on_p2 && algo == FXA_TAPE_DLY && i == 1) {
            fmt_fx_width_fl(v[i], 0, fv);
        } else if (on_p2 && algo == FXA_BEADY && i == 2) {
            bip = 1;
            fmt_signed((kv - 50) * 2, "%", v[i]);
        } else if (on_p2 && algo == FXA_TAPE_DLY && i == 3) {
            fv = (float)pat.fx.fx1_tone * 0.01f;
            fmt_tape_tone_fl(v[i], fv);
        } else {
            fmt_u_suf(kv, "%", v[i]);
        }
        draw_dial_lfo(KNOB_COL(i), KNOB_Y, KNOB_RAD, fv, bip, klbl, v[i], col,
                      on_p2 ? LD_NONE : (uint8_t)(LD_FX1_K1 + i));
    }
}

/* ----------------------------------------------------- Large UI (GLO -> LARGE UI) --- */
/* High-contrast R1 (2x2 grid) + K1 (fullscreen turned knob) + L1 (5-row FONT_M menus),
 * matching Crescent's Large UI architecture verbatim with Flare's solar-plasma palette. */
static APP_MINSIZE __attribute__((noinline)) void lui_fit_text(
    int32_t cx, int32_t y, int32_t max_w, const char *s,
    const felucca_font_t *big, const felucca_font_t *small, uint16_t col)
{
    const felucca_font_t *f = big;
    int32_t w;
    if (!s || !s[0]) return;
    if (text_w(f, s) > max_w) f = small;
    if (f == &FONT_B && text_w(f, s) > max_w) f = &FONT_S;
    if (f == &FONT_S && text_w(f, s) > max_w) f = &FONT_XS;
    w = text_w(f, s);
    if (f != big) y += (big == &FONT_M) ? 5 : 2;
    cv_text(cx - w / 2, y, f, s, col);
}

/* 2x-scaled FONT_B (~30 px tall bold) for fullscreen K1 knob value, 0 B extra font Flash.
 * Uses y=222..239 as temporary scratchpad, so call BEFORE drawing anything at the bottom edge. */
static APP_MINSIZE __attribute__((noinline)) void lui_text_2x(int32_t cx, int32_t y, const char *s, uint16_t col)
{
    int32_t w = s ? text_w(&FONT_B, s) : 0;
    if (w > 0 && w * 2 <= 220) {
        int32_t dx = cx - w, r, c;
        cv_rect(0, 222, w + 4, 18, C_BLACK);
        cv_text(1, 223, &FONT_B, s, col);
        for (r = 0; r < 18; r++) {
            for (c = 0; c < w + 2; c++) {
                cv_px_t px = cv_px[(uint32_t)(222 + r) * 240u + (uint32_t)c];
                int32_t tx = dx + c * 2, ty = y + r * 2;
                if (px && tx >= 0 && tx < 239 && ty >= 0 && ty < 239) {
                    cv_px_t *p = &cv_px[(uint32_t)ty * 240u + (uint32_t)tx];
                    p[0] = px; p[1] = px; p[240] = px; p[241] = px;
                }
            }
        }
        cv_rect(0, 222, w + 4, 18, C_BLACK);
    } else if (s && s[0]) {
        lui_fit_text(cx, y + 6, 220, s, &FONT_M, &FONT_B, col);
    }
}

static APP_MINSIZE __attribute__((noinline)) void lui_bar(
    int32_t x, int32_t y, int32_t w, int32_t h, float v, int bipolar, uint16_t col)
{
    int32_t iw = w - 4, ih = h - 4;
    outline(x, y, w, h, C_GRAY);
    if (bipolar) {
        int32_t mid = x + w / 2;
        float cv = fm_clampf(v, -1.0f, 1.0f);
        int32_t hw = iw / 2;
        int32_t fw = (int32_t)(fm_fabsf(cv) * (float)hw + 0.5f);
        if (fw > hw) fw = hw;
        if (fw > 0) cv_rect(cv >= 0.0f ? mid : mid - fw, y + 2, fw, ih, col);
        cv_rect(mid - 1, y + 1, 2, h - 2, FL_WHITE);
    } else {
        int32_t fw = (int32_t)(fm_clampf(v, 0.0f, 1.0f) * (float)iw + 0.5f);
        if (fw > 0) cv_rect(x + 2, y + 2, fw, ih, col);
    }
}

static APP_MINSIZE __attribute__((noinline)) void lui_list_hdr(const char *badge, const char *hdr, int32_t cur_pos, int32_t n)
{
    char cnt[12], nb[6];
    int32_t lx = 6;
    itoa_dec(cur_pos + 1, cnt);
    str_append(cnt, "/");
    itoa_dec(n, nb);
    str_append(cnt, nb);
    if (badge && badge[0]) {
        int32_t bw = text_w(&FONT_B, badge) + 8;
        cv_rect(6, 5, bw, 19, FL_ORANGE);
        cv_text(10, 7, &FONT_B, badge, C_BLACK);
        lx = 10 + bw;
    }
    if (hdr && hdr[0]) {
        int32_t avail = 230 - text_w(&FONT_B, cnt) - lx;
        const felucca_font_t *hf = text_w(&FONT_B, hdr) > avail ? &FONT_S : &FONT_B;
        cv_text(lx, 7, hf, hdr, FL_WHITE);
    }
    cv_text(234 - text_w(&FONT_B, cnt), 7, &FONT_B, cnt, FL_ORANGE);
    cv_line(4, 29, 235, 29, C_LINE);
}

static APP_MINSIZE __attribute__((noinline)) void lui_list_row(
    int32_t i, int on, const char *left, const char *right, uint16_t fg_l, uint16_t fg_r)
{
    int32_t ry = 35 + i * LUI_LIST_ROW_H;
    int32_t rw = 0;
    const felucca_font_t *lf = &FONT_M;
    if (on) cv_rect(4, ry, 232, 36, FL_ORANGE);
    if (right && right[0]) {
        const felucca_font_t *rf = text_w(&FONT_B, right) > 116 ? &FONT_S : &FONT_B;
        if (rf == &FONT_S && text_w(rf, right) > 124) rf = &FONT_XS;
        int32_t tw = text_w(rf, right);
        cv_text(230 - tw, ry + (rf == &FONT_B ? 10 : 12), rf, right, on ? C_BLACK : fg_r);
        rw = tw + 8;
    }
    if (left && left[0]) {
        int32_t avail = 218 - rw;
        if (text_w(lf, left) > avail) lf = &FONT_B;
        if (lf == &FONT_B && text_w(lf, left) > avail) lf = &FONT_S;
        if (lf == &FONT_S && text_w(lf, left) > avail) lf = &FONT_XS;
        cv_text(10, ry + (lf == &FONT_M ? 6 : 10), lf, left, on ? C_BLACK : fg_l);
    }
}

static APP_MINSIZE __attribute__((noinline)) int32_t lui_win(int32_t cur, int32_t n, int32_t lim, int32_t *vis_out)
{
    int32_t vis = n < lim ? n : lim;
    int32_t top = cur - vis / 2;
    if (top > n - vis) top = n - vis;
    if (top < 0) top = 0;
    if (vis_out) *vis_out = vis;
    return top;
}

static APP_MINSIZE __attribute__((noinline)) void lui_perf_cell(
    int32_t x, int32_t y, int32_t w, const char *lbl, const char *val,
    const felucca_font_t *vf, uint16_t col)
{
    int32_t cx = x + w / 2;
    cv_text(cx - text_w(&FONT_S, lbl) / 2, y, &FONT_S, lbl, FL_GRAY);
    lui_fit_text(cx, y + 18, w - 4, val, vf, &FONT_B, col);
}

/* Exact Crescent SAVE (PATTERNS) screen UI: 00 INIT + 16 flash slots, D and * markers,
 * OVERWRITE/CLEAR confirm banner, 4x10 RENAME editor, K1 SLOT, K2 LOAD/REV, K3 RENAME, K4 CLEAR/NEW */
static APP_MINSIZE void draw_screen_save(void)
{
    char nbuf[4], hdr_r[12];
    pat_slot_hdr_t cur_h;
    int cur_occ = (preset_cursor >= 1u) && pat_bank_read_hdr((uint8_t)(preset_cursor - 1u), &cur_h);

    if (preset_cursor == 0u) {
        str_set(hdr_r, "INIT");
    } else {
        preset_fmt_num(nbuf, preset_cursor);
        str_set(hdr_r, nbuf);
        str_append(hdr_r, "/16");
    }

    if (preset_renaming) {
        int32_t i;
        char cstr[4], pstr[8];
        preset_fmt_num(nbuf, preset_cursor);
        itoa_dec((int32_t)preset_ren_pos + 1, pstr);
        if (preset_ren_buf[preset_ren_pos] == ' ') str_set(cstr, "SPC");
        else { cstr[0] = preset_ren_buf[preset_ren_pos]; cstr[1] = 0; }

        if (glo.large_ui) {
            char r_hdr[14];
            str_set(r_hdr, "REN "); str_append(r_hdr, nbuf);
            cv_text(6, 5, &FONT_B, r_hdr, FL_WHITE);
            cv_text(234 - text_w(&FONT_B, "SAVE=OK"), 5, &FONT_B, "SAVE=OK", FL_ORANGE);
            cv_line(4, 24, 235, 24, C_LINE);
            /* Full 11-char name strip in bold FONT_B with high-contrast inverted cursor */
            for (i = 0; i < (int32_t)PAT_NAME_MAX; i++) {
                int32_t cx = 12 + i * 20, cy = 29;
                int on = (i == (int32_t)preset_ren_pos);
                char ch[2];
                ch[0] = preset_ren_buf[i]; ch[1] = 0;
                if (on) cv_rect(cx, cy, 18, 24, FL_ORANGE);
                else outline(cx, cy, 18, 24, C_LINE);
                cv_text(cx + (18 - text_w(&FONT_B, ch)) / 2, cy + 4, &FONT_B, ch, on ? C_BLACK : FL_WHITE);
                if (on) cv_rect(cx + 1, cy + 26, 16, 3, FL_ORANGE);
            }
            /* 2x2 Large UI knob grid for K1 POS, K2 CHAR, K3 DEL, K4 END */
            {
                static const char *const LBL[4] = { "POS", "CHAR", "DEL", "END" };
                const char *val[4];
                float kv[4];
                str_append(pstr, "/11");
                val[0] = pstr; val[1] = cstr; val[2] = "BKSP"; val[3] = "TRIM";
                kv[0] = (float)preset_ren_pos / (float)(PAT_NAME_MAX - 1u);
                kv[1] = (float)preset_alpha_idx(preset_ren_buf[preset_ren_pos]) / (float)(PRESET_ALPHA_N - 1);
                kv[2] = -1.0f; kv[3] = -1.0f;
                for (i = 0; i < 4; i++) {
                    int32_t bx = (i & 1) ? 123 : 5;
                    int32_t by = (i & 2) ? 152 : 64;
                    outline(bx, by, 112, 82, i == 1 ? FL_ORANGE : C_GRAY);
                    if (i == 1) outline(bx + 1, by + 1, 110, 80, FL_ORANGE);
                    lui_fit_text(bx + 56, by + 6, 102, LBL[i], &FONT_B, &FONT_S, FL_ORANGE);
                    if (i == 1)
                        lui_text_2x(bx + 56, by + 23, val[i], FL_WHITE);
                    else
                        lui_fit_text(bx + 56, by + (kv[i] >= 0.0f ? 29 : 36), 102, val[i], &FONT_M, &FONT_B, FL_WHITE);
                    if (kv[i] >= 0.0f)
                        lui_bar(bx + 8, by + 62, 96, 12, kv[i], 0, FL_ORANGE);
                }
            }
            return;
        }

        cv_text(8, 6, &FONT_B, "RENAME", FL_WHITE);
        cv_text(234 - text_w(&FONT_XS, hdr_r), 8, &FONT_XS, hdr_r, FL_ORANGE);
        cv_text(8, 25, &FONT_XS, "SLOT", C_GRAY);
        cv_text(40, 25, &FONT_XS, nbuf, FL_ORANGE);
        cv_text(72, 25, &FONT_XS, "SAVE = COMMIT", C_GRAY);

        for (i = 0; i < (int32_t)PAT_NAME_MAX; i++) {
            int32_t cx = 18 + i * 18, cy = 43;
            int on = (i == (int32_t)preset_ren_pos);
            char ch[2];
            ch[0] = preset_ren_buf[i]; ch[1] = 0;
            if (on) cv_rect(cx, cy, 16, 22, FL_ORANGE);
            else outline(cx, cy, 16, 22, C_LINE);
            cv_text(cx + (16 - text_w(&FONT_S, ch)) / 2, cy + 4, &FONT_S, ch, on ? C_BLACK : FL_WHITE);
            if (on) cv_rect(cx + 2, cy + 24, 12, 2, FL_ORANGE);
        }
        {
            int ai = preset_alpha_idx(preset_ren_buf[preset_ren_pos]);
            for (i = 0; i < PRESET_ALPHA_N; i++) {
                int32_t col = i % 10, row = i / 10;
                int32_t gx = 10 + col * 22, gy = 74 + row * 21;
                int sel = (i == ai);
                char ch[2];
                ch[0] = PRESET_ALPHA[i] == ' ' ? '_' : PRESET_ALPHA[i]; ch[1] = 0;
                if (sel) cv_rect(gx, gy, 20, 18, FL_ORANGE);
                cv_text(gx + (20 - text_w(&FONT_S, ch)) / 2, gy + 1, &FONT_S, ch,
                        sel ? C_BLACK : (PRESET_ALPHA[i] == ' ' ? C_DIM : C_GRAY));
            }
        }
        draw_dial(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)preset_ren_pos / (float)(PAT_NAME_MAX - 1u), 0, "POS", pstr, FL_ORANGE);
        draw_dial(KNOB_COL(1), KNOB_Y, KNOB_RAD, (float)preset_alpha_idx(preset_ren_buf[preset_ren_pos]) / (float)(PRESET_ALPHA_N - 1), 0, "CHAR", cstr, FL_ORANGE);
        draw_dial(KNOB_COL(2), KNOB_Y, KNOB_RAD, 0.0f, 0, "DEL", "BKSP", FL_ORANGE);
        draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, 0.0f, 0, "END", "TRIM", FL_ORANGE);
        return;
    }

    {
        int lui = glo.large_ui != 0u;
        int32_t total = (int32_t)PAT_BANK_COUNT + 1;
        int32_t vis, top = lui_win((int32_t)preset_cursor, total, lui ? 4 : 7, &vis), i;
        if (lui) {
            lui_list_hdr(0, "PATTERNS", (int32_t)preset_cursor, total);
        } else {
            cv_text(8, 6, &FONT_B, "PATTERNS", FL_WHITE);
            cv_text(234 - text_w(&FONT_XS, hdr_r), 8, &FONT_XS, hdr_r, FL_ORANGE);
        }
        for (i = 0; i < vis; i++) {
            int32_t row = top + i;
            int on = (row == (int32_t)preset_cursor);
            char line[24], tag[4];
            uint16_t fg;
            tag[0] = 0;
            preset_fmt_num(nbuf, (uint8_t)row);
            str_set(line, nbuf);
            str_append(line, " ");
            if (row == 0) {
                str_append(line, lui ? "INIT" : "INIT PATCH");
                fg = FL_YELLOW;
            } else {
                pat_slot_hdr_t h;
                if (pat_bank_read_hdr((uint8_t)(row - 1), &h)) {
                    str_append(line, h.name);
                    fg = (row == (int32_t)active_pat_slot) ? FL_ORANGE : FL_WHITE;
                } else {
                    str_append(line, "---");
                    fg = C_DIM;
                }
            }
            if (lui) {
                if (row == (int32_t)glo.def_slot) str_append(tag, "D");
                if (row > 0 && row == (int32_t)active_pat_slot) str_append(tag, "*");
                lui_list_row(i, on, line, tag, fg, FL_YELLOW);
            } else {
                int32_t ry = 28 + i * 18;
                if (on) cv_rect(6, ry, 228, 16, FL_ORANGE);
                cv_text(10, ry + 2, &FONT_S, line, on ? C_BLACK : fg);
                if (row == (int32_t)glo.def_slot)
                    cv_text(211, ry + 2, &FONT_S, "D", on ? C_BLACK : FL_ORANGE_DIM);
                if (row > 0 && row == (int32_t)active_pat_slot)
                    cv_text(222, ry + 2, &FONT_S, "*", on ? C_BLACK : FL_YELLOW);
            }
        }
    }

    if (preset_confirm != 0u) {
        char pmsg[28];
        uint16_t bc = (preset_confirm == 2u) ? FL_RED : FL_ORANGE;
        int32_t by = glo.large_ui ? 194 : 152, bh = glo.large_ui ? 42 : 22;
        preset_fmt_num(nbuf, preset_cursor);
        str_set(pmsg, preset_confirm == 2u ? "CLEAR " : "OVERWRITE ");
        str_append(pmsg, nbuf);
        str_append(pmsg, "? SAVE");
        cv_rect(4, by, 232, bh, C_BLACK);
        outline(4, by, 232, bh, bc);
        lui_fit_text(120, by + (glo.large_ui ? 13 : 4), 224, pmsg, glo.large_ui ? &FONT_B : &FONT_S, &FONT_S, bc);
        if (glo.large_ui) return;
    }

    if (preset_cursor == 0u) str_set(nbuf, "00");
    else preset_fmt_num(nbuf, preset_cursor);
    if (glo.large_ui) {
        const char *lbl[4];
        const char *val[4];
        int32_t i;
        lbl[0] = "SLOT"; val[0] = nbuf;
        lbl[1] = "LOAD"; val[1] = pat_revert_valid ? "REV" : "TURN>";
        lbl[2] = "REN";  val[2] = cur_occ ? "EDIT" : "---";
        if (!cur_occ && preset_cursor >= 1u) { lbl[3] = "NEW"; val[3] = "TURN>"; }
        else { lbl[3] = "CLR"; val[3] = cur_occ ? "DEL" : "---"; }
        for (i = 0; i < 4; i++) {
            int32_t bx = 4 + i * 59;
            outline(bx, 195, 55, 42, C_GRAY);
            lui_fit_text(bx + 27, 198, 51, lbl[i], &FONT_S, &FONT_XS, FL_ORANGE);
            lui_fit_text(bx + 27, 217, 51, val[i], &FONT_B, &FONT_S, val[i][0] == '-' ? C_DIM : FL_WHITE);
        }
        return;
    }
    draw_dial(KNOB_COL(0), KNOB_Y, KNOB_RAD, (float)preset_cursor / (float)PAT_BANK_COUNT, 0, "SLOT", nbuf, FL_ORANGE);
    draw_dial(KNOB_COL(1), KNOB_Y, KNOB_RAD, 0.5f, 1, "LOAD", pat_revert_valid ? "REV/LD" : "TURN>", FL_ORANGE);
    draw_dial(KNOB_COL(2), KNOB_Y, KNOB_RAD, cur_occ ? 1.0f : 0.0f, 0, "RENAME", cur_occ ? "EDIT" : "---", FL_ORANGE);
    if (preset_confirm != 0u)
        draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, 1.0f, 0, "CANCEL", "<TURN", FL_RED);
    else if (!cur_occ && preset_cursor >= 1u)
        draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, 0.0f, 0, "NEW", "TURN>", FL_ORANGE);
    else
        draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, 0.0f, 0, "CLEAR", cur_occ ? "DEL" : "---", FL_ORANGE);
}

static APP_MINSIZE void draw_glo_perf_panel(void)
{
    char c1[8], p1[8], c2[8], p2[8], lt[8], ar[12], bld[10], sb[8];
    uint32_t c1n = prof_voice_q8 >> 8;
    uint32_t c2n = prof_fx_q8 >> 8;
    fmt_u_suf((int32_t)c1n, "%", c1);
    fmt_u_suf((int32_t)prof_c1_peak_pct, "%", p1);
    fmt_u_suf((int32_t)c2n, "%", c2);
    fmt_u_suf((int32_t)prof_c2_peak_pct, "%", p2);
    itoa_dec((int32_t)prof_late, lt);
    itoa_dec(g_vviz.arena_used_kb, ar);
    str_append(ar, "/");
    { char tb[6]; itoa_dec(g_vviz.arena_total_kb, tb); str_append(ar, tb); str_append(ar, "K"); }
    itoa_dec((int32_t)g_sbank.count, sb);
    fmt_hex8(FM1B_BUILD, bld);

    if (glo.large_ui) {
        cv_line(4, 114, 235, 114, C_LINE);
        lui_perf_cell(4,   118, 76, "C1",    c1, &FONT_M, c1n > 90u ? FL_RED : FL_ORANGE);
        lui_perf_cell(82,  118, 76, "PK1",   p1, &FONT_M, prof_c1_peak_pct > 90u ? FL_RED : FL_YELLOW);
        lui_perf_cell(160, 118, 76, "LATE",  lt, &FONT_M, prof_late ? FL_RED : C_DIM);
        lui_perf_cell(4,   178, 76, "C2",    c2, &FONT_M, c2n > 90u ? FL_RED : FL_ORANGE);
        lui_perf_cell(82,  178, 76, "PK2",   p2, &FONT_M, prof_c2_peak_pct > 90u ? FL_RED : FL_YELLOW);
        lui_perf_cell(160, 178, 76, "ARENA", ar, &FONT_B, FL_WHITE);
        return;
    }

    cv_line(8, 150, 232, 150, C_LINE);
    /* Row 1: Separate Core 1 live/peak, Core 2 live/peak, and LATE count */
    cv_text(8,   156, &FONT_T, "C1",   C_GRAY); cv_text(8,   169, &FONT_XS, c1, c1n > 90u ? FL_RED : FL_ORANGE);
    cv_text(52,  156, &FONT_T, "PK1",  C_GRAY); cv_text(52,  169, &FONT_XS, p1, prof_c1_peak_pct > 90u ? FL_RED : FL_YELLOW);
    cv_text(102, 156, &FONT_T, "C2",   C_GRAY); cv_text(102, 169, &FONT_XS, c2, c2n > 90u ? FL_RED : FL_ORANGE);
    cv_text(146, 156, &FONT_T, "PK2",  C_GRAY); cv_text(146, 169, &FONT_XS, p2, prof_c2_peak_pct > 90u ? FL_RED : FL_YELLOW);
    cv_text(196, 156, &FONT_T, "LATE", C_GRAY); cv_text(196, 169, &FONT_XS, lt, prof_late ? FL_RED : C_GRAY);

    /* Row 2: Arena, Samples, Build ID */
    cv_text(8,   192, &FONT_T, "ARENA", C_GRAY); cv_text(8,   205, &FONT_XS, ar, FL_WHITE);
    cv_text(86,  192, &FONT_T, "SMPL",  C_GRAY); cv_text(86,  205, &FONT_XS, sb, FL_WHITE);
    cv_text(142, 192, &FONT_T, "DEV",   C_GRAY); cv_text(142, 205, &FONT_XS, bld, FL_WHITE);
    cv_text(8,   224, &FONT_T, "TURN SELECT OR K4 TO RESET PEAK", C_DIM);
}

static float glo_row_value(int idx, char *val)
{
    val[0] = 0;
    switch (idx) {
    case GLO_CLOCK:
        str_set(val, glo.clock_src == 0 ? "INT" : (glo.clock_src == 1 ? "MIDI" : "TRS"));
        return (float)glo.clock_src * 0.5f;
    case GLO_LARGE_UI:
        str_set(val, glo.large_ui ? "ON" : "OFF");
        return (float)glo.large_ui;
    case GLO_MIDI_CH:
        if (glo.midi_ch == 0) str_set(val, "OMNI");
        else { val[0] = 'C'; val[1] = 'H'; val[2] = ' '; itoa_dec((int32_t)glo.midi_ch, val + 3); }
        return (float)glo.midi_ch / 16.0f;
    case GLO_PANIC:
        str_set(val, "TURN");
        return 0.0f;
    case GLO_PERF:
        str_set(val, "VIEW");
        return 0.0f;
    case GLO_SCALE: {
        uint8_t sc = glo.scale < N_SCALE ? glo.scale : SCALE_12TET;
        str_set(val, SCALE_NAMES[sc]);
        if (sc != SCALE_12TET) {
            str_append(val, " (");
            str_append(val, SCALE_ROOT_NAMES[glo.scale_root % 12u]);
            str_append(val, ")");
        }
        return (float)sc / (float)(N_SCALE - 1);
    }
    case GLO_SWING:
        fmt_u_suf(glo.swing, "%", val);
        return (float)(glo.swing - 50) / 25.0f;
    case GLO_TEMPO:
        fmt_u_suf(glo.tempo_bpm, " BPM", val);
        return (float)(glo.tempo_bpm - 20) / 280.0f;
    case GLO_VISUALS:
        str_set(val, glo.visuals ? "STILL" : "LIVE");
        return (float)glo.visuals;
    default:
        return 0.0f;
    }
}

static APP_MINSIZE void draw_screen_glo(void)
{
    int i;
    char val[24], sel_val[24];
    float sel_norm = 0.0f;
    sel_val[0] = 0;

    if (glo.large_ui) {
        int32_t vis, top = lui_win((int32_t)glo_sel, N_GLO, glo_sel == GLO_PERF ? 2 : LUI_LIST_VIS, &vis);
        lui_list_hdr(0, "GLOBAL", (int32_t)glo_sel, N_GLO);
        for (i = 0; i < (int)vis; i++) {
            int idx = (int)(top + i);
            (void)glo_row_value(idx, val);
            lui_list_row(i, idx == (int)glo_sel, GLO_NAMES[idx], val, FL_WHITE, FL_ORANGE);
        }
        if (glo_sel == GLO_PERF) draw_glo_perf_panel();
        return;
    }

    for (i = 0; i < N_GLO; i++) {
        int32_t y = 3 + i * 16;
        int on = (i == (int)glo_sel);
        float nv = glo_row_value(i, val);
        if (on) outline(6, y - 1, 228, 16, FL_ORANGE);
        cv_text(12, y, &FONT_S, GLO_NAMES[i], on ? FL_ORANGE : FL_ORANGE_DIM);
        if (val[0]) cv_text(228 - text_w(&FONT_S, val), y, &FONT_S, val, on ? FL_WHITE : C_GRAY);
        if (on) { str_set(sel_val, val); sel_norm = nv; }
    }

    if (glo_sel == GLO_PERF) {
        draw_glo_perf_panel();
    } else {
        char bld[10];
        fmt_hex8(FM1B_BUILD, bld);
        cv_line(8, 150, 232, 150, C_LINE);
        cv_text(12, 174, &FONT_S, GLO_NAMES[glo_sel], FL_ORANGE);
        cv_text(12, 198, &FONT_T, "FLARE DEV", C_GRAY);
        cv_text(12, 212, &FONT_XS, bld, C_DIM);
        if (glo_sel == GLO_SCALE) {
            uint8_t sc = glo.scale < N_SCALE ? glo.scale : SCALE_12TET;
            uint8_t rt = glo.scale_root % 12u;
            draw_dial(KNOB_COL(2), KNOB_Y, KNOB_RAD, (float)rt / 11.0f, 0, "ROOT", SCALE_ROOT_NAMES[rt], FL_ORANGE);
            draw_dial(KNOB_COL(3), KNOB_Y, KNOB_RAD, sel_norm, 0, "SCALE", SCALE_NAMES[sc], FL_ORANGE);
        } else {
            draw_dial(198, 188, 16, sel_norm, 0, GLO_NAMES[glo_sel], sel_val, FL_ORANGE);
        }
    }
}

static APP_MINSIZE void draw_list_rows(const char *badge, const char *title,
                                       const char *const *names, int count, int cur)
{
    if (glo.large_ui) {
        int32_t vis, top = lui_win((int32_t)cur, (int32_t)count, LUI_LIST_VIS, &vis), i;
        lui_list_hdr(badge, title, (int32_t)cur, (int32_t)count);
        for (i = 0; i < vis; i++) {
            int32_t idx = top + i;
            lui_list_row(i, idx == cur, names[idx], 0, FL_WHITE, FL_WHITE);
        }
        return;
    }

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

    if (count > VIS) {
        int32_t trk_y = 38, trk_h = VIS * ROW_H - 2;
        int32_t th = (trk_h * VIS) / count;
        if (th < 14) th = 14;
        int32_t ty = trk_y + ((trk_h - th) * top) / (count - VIS);
        cv_rect(229, trk_y, 3, trk_h, C_LINE);
        cv_rect(229, ty,    3, th,    FL_ORANGE);
    }
}

/* Exact Crescent-style LFO Destination Picker: shows "DEST: LIVE PARAM" per row! */
static int lfodest_desc_fl(const track_cfg_t *c, uint8_t id, char out[20])
{
    static const char *const L_TAPE1[4] = { "TIME",     "FEEDBACK", "WEAR",    "DRIVE"   };
    static const char *const L_PP[4]    = { "TIME",     "FEEDBACK", "WIDTH",   "TONE"    };
    static const char *const L_BD1[4]   = { "TIME",     "SIZE",     "DENSITY", "SHAPE"   };
    static const char *const L_CL_GR[4] = { "POSITION", "SIZE",     "DENSITY", "TEXTURE" };
    static const char *const L_CL_LP[4] = { "TIME",     "SIZE",     "FEEDBACK","TEXTURE" };
    static const char *const L_CL_ST[4] = { "POSITION", "SIZE",     "FEEDBACK","TEXTURE" };
    static const char *const L_TRY1[4]  = { "COUPLE",   "DRIVE",    "RATIO",   "FILTER"  };
    uint8_t bm = c->bark_mode < N_BARK ? c->bark_mode : BARK_BYPASS;
    uint8_t ft = c->flt_type < N_FLT ? c->flt_type : FLT_LP12;
    uint8_t fa = pat.fx.fx1_algo < N_FXA ? pat.fx.fx1_algo : FXA_TAPE_DLY;
    uint8_t fb = pat.fx.fx2_algo < N_FXB ? pat.fx.fx2_algo : FXB_HALL;
    uint8_t md = pat.fx.mst_drv_type < N_MDRV ? pat.fx.mst_drv_type : MDRV_TAPE;
    out[0] = 0;
    switch (id) {
    case LD_NONE:      return 1;
    case LD_BARK_BIAS: str_set(out, bm == BARK_CRUSH ? "BITS" : (bm == BARK_DRYAD ? "FOLD" : "BIAS")); return bm != BARK_BYPASS;
    case LD_BARK_DRV:  str_set(out, bm == BARK_CRUSH ? "RATE" : "DRIVE"); return bm != BARK_BYPASS;
    case LD_BARK_LVL:  str_set(out, "LEVEL"); return bm != BARK_BYPASS;
    case LD_BARK_RM:   str_set(out, "RM MIX"); return 1;
    case LD_BARK_TONE: str_set(out, "TONE"); return bm != BARK_BYPASS;
    case LD_ENV_ATK:   str_set(out, "ATTACK"); return 1;
    case LD_ENV_CRV:   str_set(out, "CURVE"); return 1;
    case LD_ENV_DEC:   str_set(out, "DECAY"); return 1;
    case LD_ENV_HOLD:  str_set(out, "HOLD"); return c->env_mode == EMODE_AHD;
    case LD_FLT_CUT:   str_set(out, FLT_NAMES[ft]); return 1;
    case LD_FLT_DEC:   str_set(out, "ENV DEC"); return 1;
    case LD_FLT_ENV:   str_set(out, "ENV AMT"); return 1;
    case LD_FLT_GLD:   str_set(out, "GLIDE"); return 1;
    case LD_FLT_KEY:   str_set(out, "KEY"); return 1;
    case LD_FLT_RES:   str_set(out, "RES"); return 1;
    case LD_FX1_K1:
    case LD_FX1_K2:
    case LD_FX1_K3:
    case LD_FX1_K4: {
        int ki = (int)(id - LD_FX1_K1);
        const char *lbl = "";
        if (fa == FXA_TAPE_DLY)       lbl = L_TAPE1[ki];
        else if (fa == FXA_PING_PONG) lbl = L_PP[ki];
        else if (fa == FXA_BEADY)     lbl = L_BD1[ki];
        else if (fa == FXA_CLOUDY) {
            uint8_t cs = pat.fx.fx1_sub % N_CLD_SUB;
            lbl = (cs == CLD_SUB_GRAN) ? L_CL_GR[ki] : (cs == CLD_SUB_LOOP ? L_CL_LP[ki] : L_CL_ST[ki]);
        } else if (fa == FXA_TRYAD)   lbl = L_TRY1[ki];
        else                          lbl = sap_k_label(pat.fx.fx1_sub, ki);
        str_set(out, lbl);
        return !pat.fx.fx1_muted;
    }
    case LD_FX1_KA:
        if (fa == FXA_TAPE_DLY) { str_set(out, "TONE");  return !pat.fx.fx1_muted; }
        if (fa == FXA_TRYAD)    { str_set(out, "MORPH"); return !pat.fx.fx1_muted; }
        str_set(out, "-");
        return 0;
    case LD_FX1_RET:   str_set(out, FXA_NAMES[fa]); return !pat.fx.fx1_muted;
    case LD_FX2_DEC:   str_set(out, "DECAY"); return !pat.fx.fx2_muted;
    case LD_FX2_DIF:   str_set(out, "DIFFUSE"); return !pat.fx.fx2_muted;
    case LD_FX2_HI:    str_set(out, "HI DAMP"); return !pat.fx.fx2_muted;
    case LD_FX2_LO:    str_set(out, "LO DAMP"); return !pat.fx.fx2_muted;
    case LD_FX2_RET:   str_set(out, FXB_NAMES[fb]); return !pat.fx.fx2_muted;
    case LD_FX2_WID:   str_set(out, "WIDTH"); return !pat.fx.fx2_muted;
    case LD_MIX_LVL:   str_set(out, "LEVEL"); return 1;
    case LD_MIX_PAN:   str_set(out, "PAN"); return 1;
    case LD_MIX_SA:    str_set(out, FXA_NAMES[fa]); return 1;
    case LD_MIX_SB:    str_set(out, FXB_NAMES[fb]); return 1;
    case LD_MST_DRV:   str_set(out, MDRV_NAMES[md]); return !pat.fx.mst_bypass;
    case LD_MST_MIX:   str_set(out, "COMP MIX"); return !pat.fx.mst_bypass;
    case LD_MST_THR:   str_set(out, "THRESH"); return !pat.fx.mst_bypass;
    case LD_OSC_K1:
    case LD_OSC_K2:
    case LD_OSC_K3:
    case LD_OSC_K4: {
        int ki = (int)(id - LD_OSC_K1);
        str_set(out, (c->machine == MCH_RINGY) ? ringy_k_label(c->sub & 3u, ki) : MCH_K_LABELS[c->machine][ki]);
        return 1;
    }
    case LD_OSC_KA:
        if (c->machine == MCH_RAINS)  { str_set(out, "BODY");  return 1; }
        if (c->machine == MCH_DRYAD || c->machine == MCH_TRYAD) { str_set(out, "MORPH"); return 1; }
        if (c->machine == MCH_SWARMZ) { str_set(out, "MOD");   return 1; }
        if (c->machine == MCH_RIFTIA) { str_set(out, "TWIST"); return 1; }
        str_set(out, "-");
        return 0;
    case LD_OSC_PITCH: str_set(out, "+/-24 ST"); return 1;
    default: return 0;
    }
}

static APP_MINSIZE void draw_lfodest_list_fl(const char *badge, const track_cfg_t *c)
{
    int cur = (int)(c->lfo_dest < N_LDEST ? c->lfo_dest : 0u);
    if (glo.large_ui) {
        int32_t vis, top = lui_win((int32_t)cur, (int32_t)N_LDEST, LUI_LIST_VIS, &vis), i;
        lui_list_hdr(badge, "DEST", (int32_t)cur, (int32_t)N_LDEST);
        for (i = 0; i < vis; i++) {
            int id = (int)(top + i);
            char desc[20];
            int active = lfodest_desc_fl(c, (uint8_t)id, desc);
            lui_list_row(i, id == cur, LDEST_NAMES[id], desc,
                         active ? FL_WHITE : C_DIM, active ? FL_ORANGE : C_DIM);
        }
        return;
    }

    enum { VIS = 8, ROW_H = 22 };
    int top = cur - VIS / 2, i;
    char cnt_txt[12], nb[6];
    if (top < 0) top = 0;
    if (top + VIS > N_LDEST) top = N_LDEST - VIS;
    itoa_dec(cur + 1, cnt_txt);
    str_append(cnt_txt, "/");
    itoa_dec(N_LDEST, nb);
    str_append(cnt_txt, nb);
    draw_header(badge, "DESTINATION", cnt_txt, FL_YELLOW);

    for (i = 0; i < VIS; i++) {
        int id = top + i;
        int on = (id == cur);
        int32_t ry = 38 + i * ROW_H;
        char desc[20];
        int active = lfodest_desc_fl(c, (uint8_t)id, desc);
        if (on) cv_rect(8, ry, 216, ROW_H - 2, FL_ORANGE);
        if (!desc[0]) {
            cv_text(14, ry + 2, &FONT_S, LDEST_NAMES[id], on ? C_BLACK : FL_ORANGE_DIM);
        } else {
            char pref[16];
            str_set(pref, LDEST_NAMES[id]);
            str_append(pref, ": ");
            int32_t pw = text_w(&FONT_S, pref);
            cv_text(14, ry + 2, &FONT_S, pref, on ? C_BLACK : (active ? FL_ORANGE_DIM : C_DIM));
            cv_text(14 + pw, ry + 2, &FONT_S, desc, on ? C_BLACK : (active ? FL_WHITE : C_DIM));
        }
    }
    {
        int32_t trk_y = 38, trk_h = VIS * ROW_H - 2;
        int32_t th = (trk_h * VIS) / N_LDEST;
        if (th < 14) th = 14;
        int32_t ty = trk_y + ((trk_h - th) * top) / (N_LDEST - VIS);
        cv_rect(229, trk_y, 3, trk_h, C_LINE);
        cv_rect(229, ty,    3, th,    FL_ORANGE);
    }
}

static APP_MINSIZE void draw_mch_grouped_list(const char *badge, const track_cfg_t *c, int sub_focus)
{
    static const char *const RINGY_SUBS[4] = { "FM VOICE", "MODAL", "STRING", "SYMPATH" };
    static const uint8_t RMAP[4] = { 1, 3, 2, 0 };
    enum { VIS = 8, ROW_H = 22 };
    int fam = (int)osc_family_of(c->machine);
    int top = fam - VIS / 2, i;
    char cnt_txt[12], nb[6];
    if (top < 0) top = 0;
    if (top + VIS > N_OSCFAM) top = N_OSCFAM - VIS;

    /* Resolve right-column secondary variant list for LXR, PLAITY, RINGY, SAMPLE (ALGORITHM) */
    const char *sub_names[32];
    int nsub = 0, scur = 0;
    if (fam == OSCFAM_LXR) {
        nsub = N_LXR_SUB;
        for (i = 0; i < nsub; i++) { sub_names[i] = LXR_SUB_NAMES[i]; if (LXR_SUB_MCH[i] == c->machine) scur = i; }
    } else if (fam == OSCFAM_PLAITY) {
        nsub = N_PL_SUB;
        for (i = 0; i < nsub; i++) { sub_names[i] = PL_SUB_NAMES[i]; if (PL_SUB_MCH[i] == c->machine) scur = i; }
    } else if (fam == OSCFAM_RINGY) {
        nsub = 4;
        for (i = 0; i < 4; i++) sub_names[i] = RINGY_SUBS[i];
        scur = (int)RMAP[c->sub & 3u];
    } else if (fam == OSCFAM_SAMPLE) {
        nsub = (int)(g_sbank.count > 32u ? 32u : g_sbank.count);
        for (i = 0; i < nsub; i++) sub_names[i] = sample_bank_name(&g_sbank, (uint32_t)i);
        int32_t cur_sub = knob_val_u8(last_trk, PL_SUB, c->sub);
        scur = nsub > 0 ? (int)((uint32_t)cur_sub % (uint32_t)nsub) : 0;
    }

    if (glo.large_ui) {
        int32_t fvis, ftop = lui_win((int32_t)fam, (int32_t)N_OSCFAM, LUI_LIST_VIS, &fvis);
        lui_list_hdr(badge, "INSTRUMENT",
                     (sub_focus && nsub > 0) ? (int32_t)scur : (int32_t)fam,
                     (sub_focus && nsub > 0) ? (int32_t)nsub : (int32_t)N_OSCFAM);
        if (nsub == 0) {
            for (i = 0; i < (int)fvis; i++) {
                int idx = (int)(ftop + i);
                lui_list_row(i, idx == fam, OSCFAM_NAMES[idx], 0, FL_WHITE, FL_WHITE);
            }
            return;
        }
        /* Dual-column Large UI: keep BOTH family (PRESET) and sub-variant (ALGO) menus visible! */
        for (i = 0; i < (int)fvis; i++) {
            int idx = (int)(ftop + i);
            int on = (idx == fam);
            int32_t ry = 35 + i * LUI_LIST_ROW_H;
            if (on) cv_rect(4, ry, 108, 36, FL_ORANGE);
            cv_text(10, ry + 10, &FONT_B, OSCFAM_NAMES[idx], on ? C_BLACK : FL_WHITE);
        }
        cv_line(116, 35, 116, 231, C_LINE);
        {
            int32_t svis, stop = lui_win((int32_t)scur, (int32_t)nsub, LUI_LIST_VIS, &svis);
            for (i = 0; i < (int)svis; i++) {
                int idx = (int)(stop + i);
                int on = (idx == scur);
                int32_t ry = 35 + i * LUI_LIST_ROW_H;
                const felucca_font_t *sf = text_w(&FONT_B, sub_names[idx]) > 106 ? &FONT_S : &FONT_B;
                if (on) cv_rect(120, ry, 116, 36, FL_YELLOW);
                cv_text(126, ry + (sf == &FONT_B ? 10 : 12), sf, sub_names[idx], on ? C_BLACK : FL_GRAY);
            }
        }
        return;
    }

    if (sub_focus && nsub > 0) {
        itoa_dec(scur + 1, cnt_txt);
        str_append(cnt_txt, "/");
        itoa_dec(nsub, nb);
        str_append(cnt_txt, nb);
    } else {
        itoa_dec(fam + 1, cnt_txt);
        str_append(cnt_txt, "/");
        itoa_dec(N_OSCFAM, nb);
        str_append(cnt_txt, nb);
    }
    draw_header(badge, "INSTRUMENT", cnt_txt, FL_YELLOW);

    /* Left column: 9 alphabetical families (PRESET) — always visible even when turning ALGO */
    for (i = 0; i < VIS; i++) {
        int idx = top + i;
        int on = (idx == fam);
        int32_t ry = 38 + i * ROW_H;
        if (on) cv_rect(8, ry, 102, ROW_H - 2, FL_ORANGE);
        cv_text(13, ry + 2, &FONT_S, OSCFAM_NAMES[idx], on ? C_BLACK : FL_ORANGE_DIM);
    }
    /* Right column: secondary variant list (ALGORITHM) — always visible alongside families */
    if (nsub > 0) {
        int svis = nsub < VIS ? nsub : VIS;
        int stop = scur - svis / 2;
        if (stop < 0) stop = 0;
        if (stop + svis > nsub) stop = nsub - svis;
        cv_line(115, 38, 115, 38 + VIS * ROW_H - 2, C_LINE);
        for (i = 0; i < svis; i++) {
            int idx = stop + i;
            int on = (idx == scur);
            int32_t ry = 38 + i * ROW_H;
            if (on) cv_rect(120, ry, 108, ROW_H - 2, FL_YELLOW);
            cv_text(124, ry + 2, &FONT_S, sub_names[idx], on ? C_BLACK : C_GRAY);
        }
    }
    /* Thin scrollbar tracking active column (sub-list when scrolling ALGO > VIS, otherwise family list) */
    {
        int32_t trk_y = 38, trk_h = VIS * ROW_H - 2;
        int tot = (sub_focus && nsub > VIS) ? nsub : N_OSCFAM;
        int cur_top = (sub_focus && nsub > VIS) ? (scur - VIS / 2) : top;
        if (cur_top < 0) cur_top = 0;
        if (cur_top + VIS > tot) cur_top = tot - VIS;
        int32_t th = (trk_h * VIS) / tot;
        if (th < 14) th = 14;
        int32_t ty = (tot > VIS) ? (trk_y + ((trk_h - th) * cur_top) / (tot - VIS)) : trk_y;
        cv_rect(231, trk_y, 3, trk_h, C_LINE);
        cv_rect(231, ty,    3, th,    sub_focus ? FL_YELLOW : FL_ORANGE);
    }
}

static void draw_hot_list(void)
{
    const track_cfg_t *c = &pat.trk[last_trk];
    char tb[6];
    tb[0] = 'T'; tb[1] = (char)('1' + last_trk); tb[2] = 0;

    switch (hot_list) {
    case HL_MCH:
        draw_mch_grouped_list(tb, c, 0);
        break;
    case HL_LXR_SUB:
    case HL_PLAITY_SUB:
    case HL_SAMPLE:
    case HL_RINGY_SUB:
        draw_mch_grouped_list(tb, c, 1);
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
        draw_lfodest_list_fl(tb, c);
        break;
    case HL_SEQ_MODE:
        draw_list_rows(tb, "SEQ MODE", SEQM_NAMES, N_SEQM, (int)c->seq_mode);
        break;
    case HL_FX1:
        draw_list_rows("FX1", "SEND A", FXA_NAMES, N_FXA, (int)pat.fx.fx1_algo);
        break;
    case HL_FX1_SUB:
        if (pat.fx.fx1_algo == FXA_SAP)
            draw_list_rows("FX1", "SAP MODE", SAP_SUB_NAMES, N_SAP_SUB, (int)(pat.fx.fx1_sub % N_SAP_SUB));
        else if (pat.fx.fx1_algo == FXA_CLOUDY)
            draw_list_rows("FX1", "CLOUDY", CLD_SUB_NAMES, N_CLD_SUB, (int)(pat.fx.fx1_sub % N_CLD_SUB));
        else if (pat.fx.fx1_algo == FXA_BEADY)
            draw_list_rows("FX1", "BEADY QUAL", BEADY_QUAL_NAMES, N_BEADY_QUAL, (int)(pat.fx.fx1_sub % N_BEADY_QUAL));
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

/* Centralized Large UI renderer (K1 giant 2x turned-knob popup + R1 resting 2x2 parameter cards) */
static APP_MINSIZE __attribute__((noinline)) void draw_large_ui(const large_ui_cap_t *lui, uint32_t now)
{
    static const uint8_t ENCS[6] = { EN_K1, EN_K2, EN_K3, EN_K4, EN_SELECT, EN_ALGO };
    static const char *const BADGE[6] = { "K1", "K2", "K3", "K4", "SEL", "ALG" };
    int i, best = -1;
    uint32_t best_t = 0u;
    const lui_ctl_t *best_p = 0;

    /* K1 Fullscreen Turned-Knob Overlay: most recently turned active control within LUI_POPUP_MS */
    for (i = 0; i < 6; i++) {
        uint32_t t = ui_turned_at[ENCS[i]];
        const lui_ctl_t *p = (i < 4) ? &lui->k[i] : (i == 4 ? &lui->sel : &lui->alg);
        if (p->set && t && (now - t < LUI_POPUP_MS) && t >= best_t) {
            best = i; best_t = t; best_p = p;
        }
    }
    if (best >= 0 && best_p) {
        uint16_t accent = (best_p->col == FL_YELLOW) ? FL_YELLOW : FL_ORANGE;
        char ctx[36];
        ctx[0] = 0;
        if (lui->badge[0]) { str_append(ctx, lui->badge); if (lui->title[0]) str_append(ctx, " "); }
        if (lui->title[0]) str_append(ctx, lui->title);
        /* Draw 2x value FIRST because lui_text_2x uses y=222..239 as temporary scratchpad */
        lui_text_2x(120, 90, best_p->val, best_p->col == C_DIM ? C_DIM : FL_WHITE);
        cv_rect(10, 10, 48, 24, accent);
        cv_text(34 - text_w(&FONT_B, BADGE[best]) / 2, 14, &FONT_B, BADGE[best], C_BLACK);
        if (ctx[0]) {
            const felucca_font_t *cf = text_w(&FONT_B, ctx) > 164 ? &FONT_S : &FONT_B;
            if (cf == &FONT_S && text_w(cf, ctx) > 164) cf = &FONT_XS;
            cv_text(228 - text_w(cf, ctx), 14, cf, ctx, accent);
        }
        lui_fit_text(120, 50, 216, best_p->label, &FONT_M, &FONT_B, accent);
        lui_bar(16, 152, 208, 24, best_p->v, best_p->bipolar, best_p->col == C_DIM ? C_DIM : accent);
        if (best_p->bipolar) {
            cv_text(16, 184, &FONT_S, "-", FL_GRAY);
            cv_text(116, 184, &FONT_S, "0", FL_GRAY);
            cv_text(215, 184, &FONT_S, "+", FL_GRAY);
        } else {
            cv_text(16, 184, &FONT_S, "0%", FL_GRAY);
            cv_text(224 - text_w(&FONT_S, "100%"), 184, &FONT_S, "100%", FL_GRAY);
        }
        outline(2, 2, 236, 236, accent);
        outline(3, 3, 234, 234, accent);
        return;
    }

    /* R1 Resting Screen: clean top header + 2x2 high-contrast text grid */
    {
        int32_t left_end = 6;
        int32_t right_end = 234;
        if (lui->badge[0]) {
            int32_t bw = text_w(&FONT_B, lui->badge) + 10;
            cv_rect(4, 5, bw, 22, FL_ORANGE);
            cv_text(9, 8, &FONT_B, lui->badge, C_BLACK);
            left_end = 10 + bw;
        }
        if (lui->right[0]) {
            int32_t rw = text_w(&FONT_XS, lui->right) + 8;
            uint16_t rc = (lui->right_col == C_DIM || lui->right_col == C_GRAY) ? C_GRAY : lui->right_col;
            int32_t rx = 236 - rw;
            cv_rect(rx, 7, rw, 18, rc);
            cv_text(rx + 4, 10, &FONT_XS, lui->right, C_BLACK);
            right_end = rx - 6;
        }
        if (lui->title[0] && right_end > left_end + 12) {
            int32_t avail = right_end - left_end;
            const felucca_font_t *tf = &FONT_M;
            int32_t tw, tx;
            if (text_w(tf, lui->title) > avail) tf = &FONT_B;
            if (tf == &FONT_B && text_w(tf, lui->title) > avail) tf = &FONT_S;
            if (tf == &FONT_S && text_w(tf, lui->title) > avail) tf = &FONT_XS;
            tw = text_w(tf, lui->title);
            tx = lui->right[0] ? left_end : (right_end - tw);
            if (tx < left_end) tx = left_end;
            cv_text(tx, tf == &FONT_M ? 3 : (tf == &FONT_B ? 7 : 10), tf, lui->title, FL_WHITE);
        }
    }
    cv_line(4, 32, 235, 32, C_LINE);

    {
        int any = 0;
        int sel_hold = lui->sel.set && ui_turned_at[EN_SELECT] &&
                       (now - ui_turned_at[EN_SELECT] < LUI_KSKA_HOLD_MS) &&
                       ui_turned_at[EN_SELECT] >= ui_turned_at[EN_K1];
        int alg_hold = lui->alg.set && ui_turned_at[EN_ALGO] &&
                       (now - ui_turned_at[EN_ALGO] < LUI_KSKA_HOLD_MS) &&
                       ui_turned_at[EN_ALGO] >= ui_turned_at[EN_K3];
        for (i = 0; i < 4; i++) if (lui->k[i].set) any = 1;
        if (!any && !sel_hold && !alg_hold) {
            lui_fit_text(120, 118, 220, "BYPASS", &FONT_M, &FONT_B, FL_GRAY);
            return;
        }
        for (i = 0; i < 4; i++) {
            int32_t cx = (i & 1) ? 123 : 5;
            int32_t cy = (i & 2) ? 140 : 38;
            const lui_ctl_t *p = &lui->k[i];
            const char *tag = 0;
            uint16_t accent;
            if (i == 0 && sel_hold) { p = &lui->sel; tag = "SEL"; }
            else if (i == 2 && alg_hold) { p = &lui->alg; tag = "ALG"; }
            if (!p->set) {
                outline(cx, cy, 112, 96, C_LINE);
                continue;
            }
            accent = (p->col == FL_YELLOW) ? FL_YELLOW : FL_ORANGE;
            outline(cx, cy, 112, 96, (tag || p->col == FL_YELLOW) ? accent : C_GRAY);
            if (tag || p->col == FL_YELLOW) outline(cx + 1, cy + 1, 110, 94, accent);
            if (tag) {
                cv_rect(cx + 5, cy + 6, 28, 15, accent);
                cv_text(cx + 8, cy + 8, &FONT_XS, tag, C_BLACK);
                lui_fit_text(cx + 72, cy + 6, 70, p->label, &FONT_B, &FONT_S, accent);
            } else {
                lui_fit_text(cx + 56, cy + 6, 102, p->label, &FONT_B, &FONT_S, accent);
            }
            lui_fit_text(cx + 56, cy + 32, 102, p->val, &FONT_M, &FONT_B, p->col == C_DIM ? C_DIM : FL_WHITE);
            lui_bar(cx + 8, cy + 73, 96, 14, p->v, p->bipolar, p->col == C_DIM ? C_DIM : accent);
        }
    }
}

static int splash_active(uint32_t now)
{
    if (!boot_splash_until) return 0;
    if (now >= boot_splash_until) {
        boot_splash_until = 0u;
        prev_keys = plat_keys();
        prev_btns = plat_buttons();
        return 0;
    }
    if (plat_ota_just_booted() && now >= BOOT_SPLASH_OTA_DISMISS_MS && (plat_keys() || plat_buttons())) {
        boot_splash_until = 0u;
        prev_keys = plat_keys();
        prev_btns = plat_buttons();
        return 0;
    }
    return 1;
}

void app_input_only(void)
{
    if (splash_active(plat_ms())) return;
    handle_inputs();
    update_leds();
}

void app_frame(void)
{
    uint32_t now = plat_ms();
    int in_splash = splash_active(now);
    if (!in_splash) {
        sync_poll();
        handle_inputs();
        update_leds();
    }

    if (hot_list != HL_NONE && now >= hot_list_until) {
        hot_list = HL_NONE;
    }

    /* Track last active audio/input time so background NOR sector GC ONLY runs in dead silence */
    {
        static uint32_t last_busy_ms = 0u;
        int audio_busy = seq_running || prev_keys != 0u || held_step >= 0 || backup_hold ||
                         g_vviz.active_mask != 0u || g_fviz.fx1_env > 0.003f ||
                         g_fviz.fx2_env > 0.003f || g_fviz.mst_in_peak > 0.003f;
        if (audio_busy || in_splash) {
            last_busy_ms = now;
        } else if (now - last_busy_ms >= 600u) {
            if (pat_bank_gc_step(0) == 0) {
                (void)work_log_gc_step(0);
            }
            last_busy_ms = now; /* at most 1 sector per 600 ms quiet window */
        }
    }

    /* Persist global settings (tempo/swing/MIDI/scale/large_ui) cleanly once playback stops & tails settle,
     * so turning TEMPO or any GLO knob while a pattern is playing NEVER stalls flash or crackles audio. */
    if (glo_dirty && !in_splash && !seq_running && !prev_keys && held_step < 0 && !backup_hold) {
        uint32_t idle_ms = now - glo_dirty_at;
        if (idle_ms >= 1200u && (g_fviz.mst_in_peak < 0.01f || idle_ms >= 2200u)) {
            save_glo_to_flash();
        }
    }

    cv_begin(240, 240, C_BLACK);
    if (in_splash) {
        draw_boot_splash();
    } else if (hot_list != HL_NONE) {
        draw_hot_list();
    } else {
        large_ui_cap_t lui;
        int use_lui = (glo.large_ui != 0u) && (screen != SCR_GLO) && (screen != SCR_SAVE);
        if (use_lui) {
            memset(&lui, 0, sizeof(lui));
            lui_cap = &lui;
        }
        switch (screen) {
        case SCR_HOME: draw_screen_home(); break;
        case SCR_EDIT: draw_screen_edit(); break;
        case SCR_ENV:  draw_screen_env();  break;
        case SCR_FLT:  draw_screen_flt();  break;
        case SCR_TFX:  draw_screen_tfx();  break;
        case SCR_LFO:  draw_screen_lfo();  break;
        case SCR_SEQ:  draw_screen_seq();  break;
        case SCR_FX:   draw_screen_fx();   break;
        case SCR_TRIG: draw_screen_trig(); break;
        case SCR_SAVE: draw_screen_save(); break;
        case SCR_GLO:  draw_screen_glo();  break;
        default:       draw_screen_home(); break;
        }
        if (use_lui) {
            lui_cap = 0;
            cv_rect(0, 0, 240, 240, C_BLACK);
            draw_large_ui(&lui, now);
        }
        if (now < toast_until) {
            const felucca_font_t *tf = glo.large_ui ? &FONT_B : &FONT_S;
            int32_t th = glo.large_ui ? 30 : 24;
            int32_t w = text_w(tf, toast_msg) + 18;
            if (w > 232) { tf = &FONT_S; w = text_w(tf, toast_msg) + 16; }
            cv_rect((240 - w) / 2, 120 - th / 2, w, th, FL_ORANGE);
            cv_text((240 - text_w(tf, toast_msg)) / 2, 120 - th / 2 + (tf == &FONT_B ? 7 : 5), tf, toast_msg, C_BLACK);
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
    if (fl_str_eq(what, "screen"))      { *got = (int)screen; return 1; }
    if (fl_str_eq(what, "track"))       { *got = (int)sel_bus; return 1; }
    if (fl_str_eq(what, "step_rec"))    { *got = (int)step_rec; return 1; }
    if (fl_str_eq(what, "white_mute"))  { *got = (int)white_mute; return 1; }
    if (fl_str_eq(what, "live_rec"))    { *got = (int)live_rec; return 1; }
    if (fl_str_eq(what, "kb_mode"))     { *got = (int)kb_mode; return 1; }
    if (fl_str_eq(what, "kb_oct"))      { *got = (int)kb_oct; return 1; }
    if (fl_str_eq(what, "fx1_muted"))   { *got = (int)pat.fx.fx1_muted; return 1; }
    if (fl_str_eq(what, "fx2_muted"))   { *got = (int)pat.fx.fx2_muted; return 1; }
    if (fl_str_eq(what, "mst_bypass"))  { *got = (int)pat.fx.mst_bypass; return 1; }
    if (fl_str_eq(what, "playing"))     { *got = (int)seq_running; return 1; }
    if (fl_str_eq(what, "page"))        { *got = (int)step_page; return 1; }
    if (fl_str_eq(what, "seq_len"))     { *got = (int)active_lane_len(sel_bus); return 1; }
    if (fl_str_eq(what, "seq_mode"))    { *got = (int)(sel_bus < N_TRACKS ? pat.trk[sel_bus].seq_mode : SEQM_STEP); return 1; }
    if (fl_str_eq(what, "euc_pulses"))  { *got = (int)(sel_bus < N_TRACKS ? pat.trk[sel_bus].euc_pulses : 0); return 1; }
    if (fl_str_eq(what, "euc_rot"))     { *got = (int)(sel_bus < N_TRACKS ? pat.trk[sel_bus].euc_rot : 0); return 1; }
    if (fl_str_eq(what, "euc_accent"))  { *got = (int)(sel_bus < N_TRACKS ? pat.trk[sel_bus].euc_accent : 0); return 1; }
    if (fl_str_eq(what, "euc_prob"))    { *got = (int)(sel_bus < N_TRACKS ? pat.trk[sel_bus].euc_prob : 0); return 1; }
    if (fl_str_eq(what, "samples"))     { *got = (int)g_sbank.count; return 1; }
    if (fl_str_eq(what, "smpl_mode"))   { *got = (int)pat.trk[last_trk].smpl_mode; return 1; }
    if (fl_str_eq(what, "clock_src"))   { *got = (int)glo.clock_src; return 1; }
    if (fl_str_eq(what, "midi_clk_n"))  { *got = (int)midi_clk_n; return 1; }
    if (fl_str_eq(what, "tempo"))       { *got = (int)glo.tempo_bpm; return 1; }
    if (fl_str_eq(what, "scale"))       { *got = (int)glo.scale; return 1; }
    if (fl_str_eq(what, "scale_root"))  { *got = (int)glo.scale_root; return 1; }
    if (fl_str_eq(what, "large_ui"))    { *got = (int)glo.large_ui; return 1; }
    if (fl_str_eq(what, "scale_math_ok")) {
        uint8_t ps = glo.scale, pr = glo.scale_root;
        int ok = 1;
        voice_set_scale(SCALE_12TET, 0u);
        ok &= fm_fabsf(voice_scale_note_f(60) - 60.0f) < 1e-4f;
        ok &= fm_fabsf(voice_scale_note_f(64) - 64.0f) < 1e-4f;
        voice_set_scale(SCALE_JUST, 0u);
        ok &= fm_fabsf(voice_scale_note_f(64) - 63.863f) < 0.002f;
        ok &= fm_fabsf(voice_scale_note_f(67) - 67.020f) < 0.002f;
        voice_set_scale(SCALE_JUST, 2u); /* D root */
        ok &= fm_fabsf(voice_scale_note_f(62) - 62.0f) < 1e-4f;
        ok &= fm_fabsf(voice_scale_note_f(66) - 65.863f) < 0.002f;
        voice_set_scale(SCALE_19EDO, 0u);
        ok &= fm_fabsf(voice_scale_note_f(79) - 72.0f) < 0.002f;
        voice_set_scale(SCALE_24EDO, 0u);
        ok &= fm_fabsf(voice_scale_note_f(61) - 60.5f) < 0.002f;
        ok &= fm_fabsf(voice_scale_note_f(84) - 72.0f) < 0.002f;
        voice_set_scale(SCALE_BOHLEN_P, 0u);
        ok &= fm_fabsf(voice_scale_note_f(73) - 79.01955f) < 0.003f;
        voice_set_scale(SCALE_PELOG, 0u);
        ok &= fm_fabsf(voice_scale_note_f(67) - 72.0f) < 0.002f;
        voice_set_scale(SCALE_SLENDRO, 0u);
        ok &= fm_fabsf(voice_scale_note_f(65) - 72.10f) < 0.002f;
        voice_set_scale(ps, pr);
        *got = ok ? 1 : 0;
        return 1;
    }
    if (fl_str_eq(what, "micro_late"))  { *got = dbg_micro_late_cnt > 0u ? 1 : 0; return 1; }
    if (fl_str_eq(what, "micro_early")) { *got = dbg_micro_early_cnt > 0u ? 1 : 0; return 1; }
    if (fl_str_eq(what, "retrig_hit"))  { *got = dbg_retrig_cnt > 0u ? 1 : 0; return 1; }
    if (fl_str_eq(what, "glo_saves_play")) { *got = (int)dbg_glo_saves_play; return 1; }
    if (fl_str_eq(what, "live_save_erases")) { *got = (int)dbg_live_erases; return 1; }
    if (fl_str_eq(what, "live_save_mutes"))  { *got = (int)dbg_live_mutes; return 1; }
    if (fl_str_eq(what, "glo_dirty"))   { *got = (int)glo_dirty; return 1; }
    if (fl_str_eq(what, "fx1_echo_hot")){ *got = g_fviz.fx1_env > 0.015f ? 1 : 0; return 1; }
    if (fl_str_eq(what, "muted0"))      { *got = (int)pat.trk[0].muted; return 1; }
    if (fl_str_eq(what, "machine0"))    { *got = (int)pat.trk[0].machine; return 1; }
    if (fl_str_eq(what, "tune0"))       { *got = (int)pat.trk[0].tune; return 1; }
    if (fl_str_eq(what, "note0"))       { *got = (int)pat.trk[0].base_note; return 1; }
    if (fl_str_eq(what, "nlen0"))       { *got = (int)pat.trk[0].note_len; return 1; }
    if (fl_str_eq(what, "swarmz_mod"))  { *got = (int)pat.trk[7].sub; return 1; }
    if (fl_str_eq(what, "bark_mode0"))  { *got = (int)pat.trk[0].bark_mode; return 1; }
    if (fl_str_eq(what, "bark_byp_unity")) {
        float y0 = fl_bark_shape(BARK_BYPASS, 0.42f, 1.0f, 1.0f);
        float y1 = fl_bark_shape(N_BARK, 0.42f, 1.0f, 1.0f);
        int od = fl_bark_overdriven(BARK_BYPASS, 0.9f, 1.0f, 1.0f) || fl_bark_overdriven(N_BARK, 0.9f, 1.0f, 1.0f);
        *got = (fm_fabsf(y0 - 0.42f) < 1e-5f && fm_fabsf(y1 - 0.42f) < 1e-5f && !od) ? 1 : 0;
        return 1;
    }
    if (fl_str_eq(what, "glide6"))      { *got = (int)pat.trk[6].glide; return 1; }
    if (fl_str_eq(what, "legato6"))     { *got = (g_vviz.legato_cnt[6] > 0u) ? 1 : 0; return 1; }
    if (fl_str_eq(what, "keytrk6"))     { *got = (int)pat.trk[6].flt_keytrk; return 1; }
    if (fl_str_eq(what, "fenv6"))       { *got = (int)pat.trk[6].flt_env; return 1; }
    if (fl_str_eq(what, "fdec6"))       { *got = (int)pat.trk[6].flt_dec; return 1; }
    if (fl_str_eq(what, "lfo_wave0"))   { *got = (int)pat.trk[0].lfo_wave; return 1; }
    if (fl_str_eq(what, "lfo_dest0"))   { *got = (int)pat.trk[0].lfo_dest; return 1; }
    if (fl_str_eq(what, "lfo_active0")) { *got = (fm_fabsf(g_vviz.lfo_val[0]) > 0.01f) ? 1 : 0; return 1; }
    if (fl_str_eq(what, "active_slot")) { *got = (int)active_pat_slot; return 1; }
    if (fl_str_eq(what, "save_cursor")) { *got = (int)preset_cursor; return 1; }
    if (fl_str_eq(what, "fx1_algo"))    { *got = (int)pat.fx.fx1_algo; return 1; }
    if (fl_str_eq(what, "fx1_page"))    { *got = (int)fx1_page; return 1; }
    if (fl_str_eq(what, "sc_src"))      { *got = (int)pat.fx.mst_sc_src; return 1; }
    if (fl_str_eq(what, "step0_on"))    { *got = (pat.steps[sel_bus][0].flags & SF_TRIG) != 0; return 1; }
    if (fl_str_eq(what, "step0_plock")) { *got = plock_step_has(&pat, sel_bus, 0); return 1; }
    if (fl_str_eq(what, "step0_sa_plock")) { *got = plock_get(&pat, last_trk, 0, PL_SEND_A, 0); return 1; }
    if (fl_str_eq(what, "step2_note"))  { *got = (int)pat.steps[sel_bus][2].note; return 1; }
    if (fl_str_eq(what, "step3_on"))    { *got = (pat.steps[sel_bus][3].flags & SF_TRIG) != 0; return 1; }
    if (fl_str_eq(what, "step3_note"))  { *got = (int)pat.steps[sel_bus][3].note; return 1; }
    if (fl_str_eq(what, "step3_cond"))  { *got = (int)step_get_cond(&pat.steps[sel_bus][3]); return 1; }
    if (fl_str_eq(what, "env_amp_hi"))  { *got = (g_vviz.env_amp[last_trk] > 0.95f) ? 1 : 0; return 1; }
    if (fl_str_eq(what, "warbly_sync_ok")) {
        const track_cfg_t *tc = &pat.trk[last_trk];
        if (!seq_running || tc->lfo_wave != LW_WARBLY || tc->lfo_rate >= 50u) {
            *got = 0;
        } else {
            float bpm = (float)(glo.tempo_bpm >= 20u ? glo.tempo_bpm : 120u);
            float base_step = (44100.0f * 15.0f) / bpm;
            float sl = seq_tick_len(seq_tick_cnt, base_step, (float)glo.swing * 0.01f);
            uint32_t ct = seq_tick_cnt > 0u ? (seq_tick_cnt - 1u) : 0u;
            float div_qn = MOD_SYNC_QN[fl_mod_hybrid_sync_idx((float)tc->lfo_rate * 0.01f)];
            float pos = (((float)ct + seq_phase / sl) * 0.25f) / div_qn;
            float exp_ph = pos - fm_floorf(pos);
            float d = fm_fabsf(g_vviz.lfo_ph[last_trk] - exp_ph);
            if (d > 0.5f) d = 1.0f - d;
            *got = (d < 0.03f) ? 1 : 0;
        }
        return 1;
    }
    if (fl_str_eq(what, "cond_xy_ok")) {
        int ok = (N_COND == 43)
              && cond_passes(COND_1_3, 0u) && !cond_passes(COND_1_3, 1u) && cond_passes(COND_1_3, 3u)
              && cond_passes(COND_3_5, 2u) && !cond_passes(COND_3_5, 0u) && cond_passes(COND_3_5, 7u)
              && cond_passes(COND_6_6, 5u) && !cond_passes(COND_6_6, 4u)
              && cond_passes(COND_7_7, 6u) && !cond_passes(COND_7_7, 0u)
              && cond_passes(COND_8_8, 7u) && !cond_passes(COND_8_8, 6u) && cond_passes(COND_8_8, 15u);
        *got = ok ? 1 : 0;
        return 1;
    }
    if (fl_str_eq(what, "init_lvl100")) {
#ifdef PLAT_HOST
        static pattern_t tmp_init;
        int ti, ok = 1;
        flare_load_init(&tmp_init);
        for (ti = 0; ti < N_TRACKS; ti++) if (tmp_init.trk[ti].level != 100u) ok = 0;
        *got = ok;
#else
        *got = 1;
#endif
        return 1;
    }
    if (fl_str_eq(what, "plaits_count")) { *got = (int)N_PL_SUB; return 1; }
    if (fl_str_eq(what, "plaits_all24_ok")) {
#ifdef PLAT_HOST
        static uint8_t test_buf[PLAITS_VOICE_BYTES] __attribute__((aligned(16)));
        int e, ok = ((int)N_PL_SUB == (int)N_PLAITS_ENGINE) && ((int)N_PLAITS_ENGINE == 24);
        for (e = 0; e < N_PL_SUB && ok; e++) {
            uint8_t m = PL_SUB_MCH[e];
            int eng = mch_to_plaits_eng(m);
            float blk[PLAITS_RENDER_BLOCK], pk = 0.0f;
            int b, j;
            if (!mch_is_plaits(m) || mch_plaits_sub_idx(m) != e) { ok = 0; break; }
            plaits_voice_init(test_buf, (uint32_t)sizeof(test_buf));
            if (!plaits_voice_engine_fits(test_buf, eng)) { ok = 0; break; }
            plaits_voice_set_engine(test_buf, eng);
            plaits_voice_set_params(test_buf, 0.45f, 0.50f, 0.55f);
            plaits_voice_note_on(test_buf, 60.0f);
            for (b = 0; b < 40; b++) {
                plaits_voice_render(test_buf, blk, PLAITS_RENDER_BLOCK, 0.25f);
                for (j = 0; j < (int)PLAITS_RENDER_BLOCK; j++) {
                    float a = fm_fabsf(blk[j]);
                    if (!(a >= 0.0f && a < 16.0f)) { ok = 0; break; }
                    if (a > pk) pk = a;
                }
            }
            if (pk < 1e-4f) ok = 0;
        }
        {
            char dx[12];
            int bk;
            for (bk = 0; bk < 3; bk++) {
                dx[0] = 0;
                plaits_sixop_patch_name(bk, 0.25f, dx);
                if (!dx[0]) ok = 0;
            }
        }
        *got = ok;
#else
        *got = 1;
#endif
        return 1;
    }
    if (fl_str_eq(what, "hot_list"))    { *got = (int)hot_list; return 1; }
    if (fl_str_eq(what, "glo_sel"))     { *got = (int)glo_sel; return 1; }
    if (fl_str_eq(what, "nan_cnt"))     { *got = (int)dbg_nan_cnt; return 1; }
    if (fl_str_eq(what, "max_steps_blk")) { *got = (int)dbg_max_steps_blk; return 1; }
    if (fl_str_eq(what, "menus_alpha")) {
        *got = list_is_alpha(OSCFAM_NAMES, 0, N_OSCFAM)
            && list_is_alpha(LXR_SUB_NAMES, 0, N_LXR_SUB)
            && list_is_alpha(PL_SUB_NAMES, 0, N_PL_SUB)
            && list_is_alpha(EMODE_NAMES, 0, N_EMODE)
            && list_is_alpha(FLT_NAMES, 0, N_FLT)
            && list_is_alpha(BARK_NAMES, 0, N_BARK)
            && list_is_alpha(LW_NAMES, 0, N_LW)
            && list_is_alpha(LMODE_NAMES, 0, N_LMODE)
            && list_is_alpha(LDEST_NAMES, 1, N_LDEST)
            && list_is_alpha(SEQM_NAMES, 0, N_SEQM)
            && list_is_alpha(FXA_NAMES, 0, N_FXA)
            && list_is_alpha(BEADY_QUAL_NAMES, 0, N_BEADY_QUAL)
            && list_is_alpha(CLD_SUB_NAMES, 0, N_CLD_SUB)
            && list_is_alpha(SAP_SUB_NAMES, 0, N_SAP_SUB)
            && list_is_alpha(FXB_NAMES, 0, N_FXB)
            && list_is_alpha(MDRV_NAMES, 0, N_MDRV)
            && list_is_alpha(SC_NAMES, 1, N_SC)
            && list_is_alpha(SCALE_NAMES, 0, N_SCALE)
            && list_is_alpha(GLO_NAMES, 0, N_GLO);
        return 1;
    }
    return 0;
}
