/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
/* 16-slot OTA-safe Log-Structured Flash Pattern Bank across all 23 sectors of PLAT_XDATA1 (0xE5000..0xFBFFF).
 * 16 logical slots + 7 pre-erased spare sectors => saving, overwriting, renaming, or clearing patterns while
 * audio is playing appends via paced 256 B NOR page writes with ZERO sector erases and ZERO audio interruption!
 * Stale sectors are reclaimed silently on boot and when transport is stopped & quiet.
 * Strictly keeps bytes 0xF00..0xFFF of every 4 KiB sector erased (0xFF) per plat.h.
 * Included from flare/app.c after state.h, flash_write_paced(), and flare_store_buf[4096] are defined. */
#pragma once

#define PAT_BANK_COUNT    16u
#define PAT_PHYS_COUNT    23u        /* PLAT_XDATA1: 0xE5000..0xFBFFF = 23 x 4 KiB sectors */
#define PAT_PHYS_NONE     0xFFu
#define PAT_BANK_BASE     0xE5000u   /* PLAT_XDATA1_LO */
#define PAT_SLOT_MAX      3840u      /* 0x000..0xEFF (< 0xF00 XDATA1 guard!) */
#define PAT_SLOT_MAGIC_V1 0x37504C46u /* legacy fixed-sector "FLP7" */
#define PAT_SLOT_MAGIC    0x38504C46u /* log-structured "FLP8" */
#define PAT_TOMB_MAGIC    0x38544C46u /* log-structured tombstone "FLT8" */
#define PAT_NAME_MAX      11u        /* 11 chars + NUL (matches pattern_t.name[12]) */

typedef struct {
    uint32_t magic;
    uint32_t crc32;
    uint16_t total_len;
    uint16_t n_steps;
    uint16_t n_locks;
    char     name[12];
} pat_slot_hdr_v1_t;

typedef struct {
    pat_slot_hdr_v1_t hdr;
    track_cfg_t       trk[N_TRACKS];
    fx_cfg_t          fx;
    uint8_t           bus_len[3];
} pat_slot_blob_v1_t;

typedef struct {
    uint32_t magic;      /* PAT_SLOT_MAGIC or PAT_TOMB_MAGIC */
    uint32_t crc32;      /* CRC32 of [8 .. total_len) */
    uint32_t seq;        /* monotonic sequence number (highest wins per slot_id) */
    uint16_t total_len;  /* total bytes (sizeof(pat_slot_hdr_t) for tombstone) */
    uint16_t n_steps;
    uint16_t n_locks;
    uint8_t  slot_id;    /* 0..15 logical pattern slot */
    uint8_t  rsv;
    char     name[12];
} pat_slot_hdr_t;

typedef struct {
    uint16_t lane_step;
    step_t   st;
} pat_packed_step_t;

typedef struct {
    pat_slot_hdr_t hdr;
    track_cfg_t    trk[N_TRACKS];
    fx_cfg_t       fx;
    uint8_t        bus_len[3];
    /* followed by pat_packed_step_t[n_steps] + plock_t[n_locks] */
} pat_slot_blob_t;

enum {
    PAT_PS_ERASED = 0,
    PAT_PS_LIVE   = 1,
    PAT_PS_DEAD   = 2,
    PAT_PS_TOMB   = 3
};

static pat_slot_hdr_t pat_hdr_cache[PAT_BANK_COUNT];
static uint8_t        pat_hdr_occ[PAT_BANK_COUNT];
static uint8_t        pat_phys[PAT_BANK_COUNT];
static uint32_t       pat_seq[PAT_BANK_COUNT];
static uint8_t        pat_phys_state[PAT_PHYS_COUNT];
static uint8_t        pat_phys_v1[PAT_PHYS_COUNT];
static uint32_t       pat_max_seq = 0u;
static uint8_t        pat_wr_cur  = 0u;
static uint8_t        pat_hdr_cached = 0u;

static uint32_t pat_crc32(const uint8_t *p, uint32_t len)
{
    uint32_t c = 0xFFFFFFFFu, i;
    static const uint32_t T[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
    };
    for (i = 0; i < len; i++) {
        c ^= p[i];
        c = (c >> 4) ^ T[c & 0xFu];
        c = (c >> 4) ^ T[c & 0xFu];
    }
    return c ^ 0xFFFFFFFFu;
}

static inline uint32_t pat_phys_addr(uint8_t phys)
{
    return PAT_BANK_BASE + (uint32_t)phys * 0x1000u;
}

static int pat_slot_is_erased(uint32_t addr, uint32_t len)
{
    const uint8_t *p = plat_data(addr);
    uint32_t i;
    if (!p) return 0;
    for (i = 0; i < len; i++) if (p[i] != 0xFFu) return 0;
    return 1;
}

static int pat_write_sector_paced(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    /* Power-loss-safe order: write payload pages first, commit 256 B header page (magic + CRC32) last! */
    if (len > 256u) {
        if (flash_write_paced(addr + 256u, buf + 256u, len - 256u) != 0) return -1;
        if (flash_write_paced(addr, buf, 256u) != 0) return -1;
    } else {
        if (flash_write_paced(addr, buf, len) != 0) return -1;
    }
    return 0;
}

static uint32_t pat_pack_to_buf_ex(uint8_t *dst, uint32_t max_len, const pattern_t *p,
                                   const char *name_override, uint8_t slot_id, uint32_t seq)
{
    pat_slot_blob_t *b = (pat_slot_blob_t *)(void *)dst;
    uint32_t off = (uint32_t)sizeof(pat_slot_blob_t);
    uint16_t ns = 0u, nl = 0u;
    int l, s;
    uint32_t i;
    if (max_len < off) return 0u;
    memset(&b->hdr, 0, sizeof(b->hdr));
    b->hdr.magic = PAT_SLOT_MAGIC;
    b->hdr.seq = seq;
    b->hdr.slot_id = slot_id;
    {
        const char *src = (name_override && name_override[0]) ? name_override : p->name;
        uint32_t k = 0u;
        while (k < PAT_NAME_MAX && src[k]) { b->hdr.name[k] = src[k]; k++; }
        while (k > 0u && b->hdr.name[k - 1u] == ' ') k--;
        b->hdr.name[k] = 0;
        if (k == 0u) memcpy(b->hdr.name, "UNTITLED", 9);
    }
    memcpy(b->trk, p->trk, sizeof(b->trk));
    b->fx = p->fx;
    memcpy(b->bus_len, p->bus_len, sizeof(b->bus_len));
    for (l = 0; l < N_BUS; l++) {
        for (s = 0; s < (int)MAX_STEPS; s++) {
            const step_t *st = &p->steps[l][s];
            if (st->flags || st->note != 0 || st->cond_micro != ((7u << 4) | COND_100)) {
                if (off + sizeof(pat_packed_step_t) <= max_len - 16u) {
                    pat_packed_step_t ps;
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
        if (p->locks[i].key != PL_EMPTY) {
            if (off + sizeof(plock_t) <= max_len) {
                memcpy(dst + off, &p->locks[i], sizeof(plock_t));
                off += (uint32_t)sizeof(plock_t);
                nl++;
            }
        }
    }
    b->hdr.total_len = (uint16_t)off;
    b->hdr.n_steps = ns;
    b->hdr.n_locks = nl;
    b->hdr.crc32 = pat_crc32(dst + 8u, off - 8u);
    return off;
}

static uint32_t pat_pack_to_buf(uint8_t *dst, uint32_t max_len, const pattern_t *p, const char *name_override)
{
    return pat_pack_to_buf_ex(dst, max_len, p, name_override, 0u, 1u);
}

static void pat_unpack_body(pattern_t *p, const char *name, const track_cfg_t *trk,
                            const fx_cfg_t *fx, const uint8_t bus_len[3],
                            const uint8_t *src, uint32_t off, uint32_t total_len,
                            uint16_t n_steps, uint16_t n_locks)
{
    uint32_t i;
    int l, s;
    flare_load_init(p);
    memcpy(p->name, name, sizeof(p->name));
    p->name[PAT_NAME_MAX] = 0;
    memcpy(p->trk, trk, sizeof(p->trk));
    p->fx = *fx;
    memcpy(p->bus_len, bus_len, sizeof(p->bus_len));
    for (l = 0; l < N_TRACKS; l++) {
        track_cfg_t *t = &p->trk[l];
        if (t->machine >= N_MCH)       t->machine   = MCH_SAMPLE;
        if (t->smpl_mode >= N_SMODE)   t->smpl_mode = SMODE_PLAY;
        if (t->env_mode >= N_EMODE)    t->env_mode  = EMODE_AD;
        if (t->flt_type >= N_FLT)      t->flt_type  = FLT_LP24;
        if (t->bark_mode >= N_BARK)    t->bark_mode = BARK_BYPASS;
        if (t->lfo_wave >= N_LW)       t->lfo_wave  = LW_TRI;
        if (t->lfo_dest >= N_LDEST)    t->lfo_dest  = LD_NONE;
        if (t->lfo_mode >= N_LMODE)    t->lfo_mode  = LMODE_FREE;
        if (t->lfo_mb_len < 1u || t->lfo_mb_len > 64u) t->lfo_mb_len = 8u;
        if (t->lfo_st_len < 1u || t->lfo_st_len > 16u) t->lfo_st_len = 8u;
        if (t->seq_mode >= N_SEQM)     t->seq_mode  = SEQM_STEP;
        if (t->clk_div >= N_DIV)       t->clk_div   = DIV_1_1;
        if (t->note_len >= N_NLEN)     t->note_len  = 0u;
        if (t->seq_len < 1u || t->seq_len > MAX_STEPS) t->seq_len = 16u;
    }
    if (p->fx.fx1_algo >= N_FXA)       p->fx.fx1_algo     = FXA_TAPE_DLY;
    if (p->fx.fx2_algo >= N_FXB)       p->fx.fx2_algo     = FXB_HALL;
    if (p->fx.mst_drv_type >= N_MDRV)  p->fx.mst_drv_type = MDRV_WARM;
    if (p->fx.mst_sc_src >= N_SC)      p->fx.mst_sc_src   = SC_OFF;
    for (l = 0; l < 3; l++) {
        if (p->bus_len[l] < 1u || p->bus_len[l] > MAX_STEPS) p->bus_len[l] = 16u;
    }
    for (l = 0; l < N_BUS; l++) {
        for (s = 0; s < (int)MAX_STEPS; s++) {
            p->steps[l][s].flags = 0;
            p->steps[l][s].vel = 100;
            p->steps[l][s].cond_micro = (7u << 4) | COND_100;
        }
    }
    plock_clear_all(p);
    for (i = 0; i < n_steps && off + sizeof(pat_packed_step_t) <= total_len; i++) {
        pat_packed_step_t ps;
        memcpy(&ps, src + off, sizeof(ps));
        off += (uint32_t)sizeof(ps);
        uint8_t lane = (uint8_t)(ps.lane_step >> 7);
        uint8_t step = (uint8_t)(ps.lane_step & 127u);
        if (lane < N_BUS) p->steps[lane][step] = ps.st;
    }
    for (i = 0; i < n_locks && off + sizeof(plock_t) <= total_len && i < MAX_PLOCKS; i++) {
        memcpy(&p->locks[i], src + off, sizeof(plock_t));
        off += (uint32_t)sizeof(plock_t);
    }
    plock_rebuild_index(p);
}

static int pat_unpack_from_buf(const uint8_t *src, uint32_t len, pattern_t *p)
{
    if (len < 16u || len > PAT_SLOT_MAX) return -1;
    uint32_t magic;
    memcpy(&magic, src, sizeof(magic));
    if (magic == PAT_SLOT_MAGIC) {
        if (len < (uint32_t)sizeof(pat_slot_blob_t)) return -1;
        const pat_slot_blob_t *b = (const pat_slot_blob_t *)(const void *)src;
        if (b->hdr.total_len < (uint16_t)sizeof(pat_slot_blob_t) || b->hdr.total_len > len) return -1;
        if (pat_crc32(src + 8u, (uint32_t)b->hdr.total_len - 8u) != b->hdr.crc32) return -1;
        pat_unpack_body(p, b->hdr.name, b->trk, &b->fx, b->bus_len,
                        src, (uint32_t)sizeof(pat_slot_blob_t), b->hdr.total_len,
                        b->hdr.n_steps, b->hdr.n_locks);
        return 0;
    }
    if (magic == PAT_SLOT_MAGIC_V1) {
        if (len < (uint32_t)sizeof(pat_slot_blob_v1_t)) return -1;
        const pat_slot_blob_v1_t *b = (const pat_slot_blob_v1_t *)(const void *)src;
        if (b->hdr.total_len < (uint16_t)sizeof(pat_slot_blob_v1_t) || b->hdr.total_len > len) return -1;
        if (pat_crc32(src + 8u, (uint32_t)b->hdr.total_len - 8u) != b->hdr.crc32) return -1;
        pat_unpack_body(p, b->hdr.name, b->trk, &b->fx, b->bus_len,
                        src, (uint32_t)sizeof(pat_slot_blob_v1_t), b->hdr.total_len,
                        b->hdr.n_steps, b->hdr.n_locks);
        return 0;
    }
    return -1;
}

static inline int pat_flash_read(uint32_t off, void *dst, uint32_t n)
{
    const uint8_t *p = plat_data(off);
    if (!p) return -1;
    memcpy(dst, p, n);
    return 0;
}

static void pat_bank_refresh_cache(void)
{
    uint8_t i, s;
    memset(pat_hdr_cache, 0, sizeof(pat_hdr_cache));
    memset(pat_hdr_occ, 0, sizeof(pat_hdr_occ));
    memset(pat_seq, 0, sizeof(pat_seq));
    memset(pat_phys_state, PAT_PS_DEAD, sizeof(pat_phys_state));
    memset(pat_phys_v1, 0, sizeof(pat_phys_v1));
    for (i = 0; i < PAT_BANK_COUNT; i++) pat_phys[i] = PAT_PHYS_NONE;
    pat_max_seq = 0u;

    for (s = 0; s < PAT_PHYS_COUNT; s++) {
        uint32_t addr = pat_phys_addr(s);
        const uint8_t *raw = plat_data(addr);
        if (!raw) continue;
        if (raw[0] == 0xFFu && raw[1] == 0xFFu && raw[2] == 0xFFu && raw[3] == 0xFFu &&
            pat_slot_is_erased(addr, PAT_SLOT_MAX)) {
            pat_phys_state[s] = PAT_PS_ERASED;
            continue;
        }
        uint32_t magic;
        memcpy(&magic, raw, sizeof(magic));
        if (magic == PAT_SLOT_MAGIC) {
            pat_slot_hdr_t h;
            memcpy(&h, raw, sizeof(h));
            if (h.slot_id < PAT_BANK_COUNT &&
                h.total_len >= (uint16_t)sizeof(pat_slot_blob_t) &&
                h.total_len <= PAT_SLOT_MAX &&
                pat_crc32(raw + 8u, (uint32_t)h.total_len - 8u) == h.crc32) {
                if (h.seq > pat_max_seq) pat_max_seq = h.seq;
                uint8_t id = h.slot_id;
                if (pat_seq[id] == 0u || h.seq > pat_seq[id]) {
                    if (pat_phys[id] != PAT_PHYS_NONE) pat_phys_state[pat_phys[id]] = PAT_PS_DEAD;
                    pat_phys[id] = s;
                    pat_seq[id] = h.seq;
                    pat_hdr_cache[id] = h;
                    pat_hdr_cache[id].name[PAT_NAME_MAX] = 0;
                    pat_hdr_occ[id] = 1u;
                    pat_phys_state[s] = PAT_PS_LIVE;
                } else {
                    pat_phys_state[s] = PAT_PS_DEAD;
                }
            }
        } else if (magic == PAT_TOMB_MAGIC) {
            pat_slot_hdr_t h;
            memcpy(&h, raw, sizeof(h));
            if (h.slot_id < PAT_BANK_COUNT &&
                h.total_len == (uint16_t)sizeof(pat_slot_hdr_t) &&
                pat_crc32(raw + 8u, (uint32_t)h.total_len - 8u) == h.crc32) {
                if (h.seq > pat_max_seq) pat_max_seq = h.seq;
                uint8_t id = h.slot_id;
                if (pat_seq[id] == 0u || h.seq > pat_seq[id]) {
                    if (pat_phys[id] != PAT_PHYS_NONE) pat_phys_state[pat_phys[id]] = PAT_PS_DEAD;
                    pat_phys[id] = s;
                    pat_seq[id] = h.seq;
                    memset(&pat_hdr_cache[id], 0, sizeof(pat_hdr_cache[id]));
                    pat_hdr_occ[id] = 0u;
                    pat_phys_state[s] = PAT_PS_TOMB;
                } else {
                    pat_phys_state[s] = PAT_PS_DEAD;
                }
            }
        } else if (s < PAT_BANK_COUNT && magic == PAT_SLOT_MAGIC_V1) {
            pat_slot_hdr_v1_t hv1;
            memcpy(&hv1, raw, sizeof(hv1));
            if (hv1.total_len >= (uint16_t)sizeof(pat_slot_blob_v1_t) &&
                hv1.total_len <= PAT_SLOT_MAX &&
                pat_crc32(raw + 8u, (uint32_t)hv1.total_len - 8u) == hv1.crc32) {
                if (pat_max_seq < 1u) pat_max_seq = 1u;
                if (pat_seq[s] == 0u) {
                    pat_phys[s] = s;
                    pat_seq[s] = 1u;
                    memset(&pat_hdr_cache[s], 0, sizeof(pat_hdr_cache[s]));
                    pat_hdr_cache[s].magic = PAT_SLOT_MAGIC_V1;
                    pat_hdr_cache[s].crc32 = hv1.crc32;
                    pat_hdr_cache[s].seq = 1u;
                    pat_hdr_cache[s].total_len = hv1.total_len;
                    pat_hdr_cache[s].n_steps = hv1.n_steps;
                    pat_hdr_cache[s].n_locks = hv1.n_locks;
                    pat_hdr_cache[s].slot_id = s;
                    memcpy(pat_hdr_cache[s].name, hv1.name, sizeof(hv1.name));
                    pat_hdr_cache[s].name[PAT_NAME_MAX] = 0;
                    pat_hdr_occ[s] = 1u;
                    pat_phys_state[s] = PAT_PS_LIVE;
                    pat_phys_v1[s] = 1u;
                } else {
                    pat_phys_state[s] = PAT_PS_DEAD;
                }
            }
        }
    }
    pat_hdr_cached = 1u;
}

static int pat_bank_read_hdr(uint8_t idx0, pat_slot_hdr_t *out)
{
    if (idx0 >= PAT_BANK_COUNT) return 0;
    if (!pat_hdr_cached) pat_bank_refresh_cache();
    if (!pat_hdr_occ[idx0]) return 0;
    if (out) *out = pat_hdr_cache[idx0];
    return 1;
}

/* Reclaim ONE dead sector (or a safe tombstone once all dead data sectors are gone).
 * Returns 1 if a sector was erased, 0 if none needed, -1 on flash error. */
static int pat_bank_gc_step(int live_audio)
{
    uint8_t s, target = PAT_PHYS_NONE;
    int any_dead = 0;
    if (!pat_hdr_cached) pat_bank_refresh_cache();
    for (s = 0; s < PAT_PHYS_COUNT; s++) {
        if (pat_phys_state[s] == PAT_PS_DEAD) {
            target = s;
            any_dead = 1;
            break;
        }
    }
    if (!any_dead) {
        for (s = 0; s < PAT_PHYS_COUNT; s++) {
            if (pat_phys_state[s] == PAT_PS_TOMB) {
                target = s;
                break;
            }
        }
    }
    if (target == PAT_PHYS_NONE) return 0;
    if (live_audio) flash_mute_begin();
    int rc = flash_erase_tracked(pat_phys_addr(target));
    if (live_audio) flash_mute_end();
    if (rc != 0) return -1;
    if (pat_phys_state[target] == PAT_PS_TOMB) {
        uint8_t id;
        for (id = 0; id < PAT_BANK_COUNT; id++) {
            if (pat_phys[id] == target) pat_phys[id] = PAT_PHYS_NONE;
        }
    }
    pat_phys_state[target] = PAT_PS_ERASED;
    pat_phys_v1[target] = 0u;
    return 1;
}

static void pat_bank_gc_all_boot(void)
{
    uint8_t tries = 0u;
    while (tries++ < PAT_PHYS_COUNT) {
        if (pat_bank_gc_step(0) <= 0) break;
    }
}

static uint8_t pat_bank_alloc_erased(void)
{
    uint8_t k;
    if (!pat_hdr_cached) pat_bank_refresh_cache();
    for (k = 0; k < PAT_PHYS_COUNT; k++) {
        uint8_t s = (uint8_t)((pat_wr_cur + k) % PAT_PHYS_COUNT);
        if (pat_phys_state[s] == PAT_PS_ERASED && pat_slot_is_erased(pat_phys_addr(s), PAT_SLOT_MAX)) {
            pat_wr_cur = (uint8_t)((s + 1u) % PAT_PHYS_COUNT);
            return s;
        }
    }
    /* All 7 spare sectors exhausted during uninterrupted live saves: reclaim 1 dead sector cleanly */
    if (pat_bank_gc_step(1) > 0) {
        for (k = 0; k < PAT_PHYS_COUNT; k++) {
            uint8_t s = (uint8_t)((pat_wr_cur + k) % PAT_PHYS_COUNT);
            if (pat_phys_state[s] == PAT_PS_ERASED) {
                pat_wr_cur = (uint8_t)((s + 1u) % PAT_PHYS_COUNT);
                return s;
            }
        }
    }
    return PAT_PHYS_NONE;
}

static int pat_bank_store(uint8_t idx0, const pattern_t *p, const char *name_override)
{
    if (idx0 >= PAT_BANK_COUNT) return -1;
    if (!pat_hdr_cached) pat_bank_refresh_cache();
    uint8_t dst_phys = pat_bank_alloc_erased();
    if (dst_phys == PAT_PHYS_NONE) return -1;
    uint32_t seq = pat_max_seq + 1u;
    uint32_t len = pat_pack_to_buf_ex(flare_store_buf, PAT_SLOT_MAX, p, name_override, idx0, seq);
    if (len == 0u || len > PAT_SLOT_MAX) return -1;
    if (pat_write_sector_paced(pat_phys_addr(dst_phys), flare_store_buf, len) != 0) return -1;

    uint8_t old_phys = pat_phys[idx0];
    if (old_phys != PAT_PHYS_NONE && old_phys != dst_phys) {
        pat_phys_state[old_phys] = PAT_PS_DEAD;
    }
    pat_phys[idx0] = dst_phys;
    pat_phys_state[dst_phys] = PAT_PS_LIVE;
    pat_phys_v1[dst_phys] = 0u;
    pat_seq[idx0] = seq;
    pat_max_seq = seq;
    memcpy(&pat_hdr_cache[idx0], flare_store_buf, sizeof(pat_slot_hdr_t));
    pat_hdr_cache[idx0].name[PAT_NAME_MAX] = 0;
    pat_hdr_occ[idx0] = 1u;
    return 0;
}

static int pat_bank_load(uint8_t idx0, pattern_t *p)
{
    pat_slot_hdr_t h;
    if (!pat_bank_read_hdr(idx0, &h)) return -1;
    uint8_t phys = pat_phys[idx0];
    if (phys >= PAT_PHYS_COUNT) return -1;
    if (pat_flash_read(pat_phys_addr(phys), flare_store_buf, h.total_len) != 0) return -1;
    return pat_unpack_from_buf(flare_store_buf, h.total_len, p);
}

static int pat_bank_clear(uint8_t idx0)
{
    if (idx0 >= PAT_BANK_COUNT) return -1;
    if (!pat_hdr_cached) pat_bank_refresh_cache();
    if (!pat_hdr_occ[idx0]) return 0;
    uint8_t dst_phys = pat_bank_alloc_erased();
    if (dst_phys == PAT_PHYS_NONE) return -1;
    pat_slot_hdr_t th;
    memset(&th, 0, sizeof(th));
    th.magic = PAT_TOMB_MAGIC;
    th.seq = pat_max_seq + 1u;
    th.total_len = (uint16_t)sizeof(th);
    th.slot_id = idx0;
    th.crc32 = pat_crc32(((const uint8_t *)&th) + 8u, (uint32_t)sizeof(th) - 8u);
    if (pat_write_sector_paced(pat_phys_addr(dst_phys), (const uint8_t *)&th, (uint32_t)sizeof(th)) != 0)
        return -1;

    uint8_t old_phys = pat_phys[idx0];
    if (old_phys != PAT_PHYS_NONE && old_phys != dst_phys) {
        pat_phys_state[old_phys] = PAT_PS_DEAD;
    }
    pat_phys[idx0] = dst_phys;
    pat_phys_state[dst_phys] = PAT_PS_TOMB;
    pat_seq[idx0] = th.seq;
    pat_max_seq = th.seq;
    memset(&pat_hdr_cache[idx0], 0, sizeof(pat_hdr_cache[idx0]));
    pat_hdr_occ[idx0] = 0u;
    return 0;
}

static int pat_bank_rename(uint8_t idx0, const char *new_name)
{
    pat_slot_hdr_t h;
    if (!pat_bank_read_hdr(idx0, &h)) return -1;
    uint8_t old_phys = pat_phys[idx0];
    if (old_phys >= PAT_PHYS_COUNT) return -1;
    if (pat_phys_v1[old_phys]) {
        /* Zero-RAM in-place V1 -> V2 upgrade inside flare_store_buf */
        uint32_t body_off_v1 = (uint32_t)sizeof(pat_slot_hdr_v1_t);
        uint32_t body_off_v2 = (uint32_t)sizeof(pat_slot_hdr_t);
        uint32_t body_len = (h.total_len > body_off_v1) ? ((uint32_t)h.total_len - body_off_v1) : 0u;
        if (body_off_v2 + body_len > PAT_SLOT_MAX) return -1;
        if (pat_flash_read(pat_phys_addr(old_phys) + body_off_v1, flare_store_buf + body_off_v2, body_len) != 0)
            return -1;
        pat_slot_hdr_t *nh = (pat_slot_hdr_t *)(void *)flare_store_buf;
        memset(nh, 0, sizeof(*nh));
        nh->magic = PAT_SLOT_MAGIC;
        nh->total_len = (uint16_t)(body_off_v2 + body_len);
        nh->n_steps = h.n_steps;
        nh->n_locks = h.n_locks;
        nh->slot_id = idx0;
    } else {
        if (pat_flash_read(pat_phys_addr(old_phys), flare_store_buf, h.total_len) != 0) return -1;
    }
    pat_slot_blob_t *b = (pat_slot_blob_t *)(void *)flare_store_buf;
    if (b->hdr.magic != PAT_SLOT_MAGIC) return -1;
    uint8_t dst_phys = pat_bank_alloc_erased();
    if (dst_phys == PAT_PHYS_NONE) return -1;
    {
        uint32_t k = 0u;
        while (k < PAT_NAME_MAX && new_name[k]) { b->hdr.name[k] = new_name[k]; k++; }
        while (k > 0u && b->hdr.name[k - 1u] == ' ') k--;
        b->hdr.name[k] = 0;
        if (k == 0u) memcpy(b->hdr.name, "UNTITLED", 9);
    }
    b->hdr.seq = pat_max_seq + 1u;
    b->hdr.slot_id = idx0;
    b->hdr.crc32 = pat_crc32(flare_store_buf + 8u, (uint32_t)b->hdr.total_len - 8u);
    if (pat_write_sector_paced(pat_phys_addr(dst_phys), flare_store_buf, b->hdr.total_len) != 0) return -1;

    if (old_phys != dst_phys) pat_phys_state[old_phys] = PAT_PS_DEAD;
    pat_phys[idx0] = dst_phys;
    pat_phys_state[dst_phys] = PAT_PS_LIVE;
    pat_seq[idx0] = b->hdr.seq;
    pat_max_seq = b->hdr.seq;
    pat_hdr_cache[idx0] = b->hdr;
    pat_hdr_cache[idx0].name[PAT_NAME_MAX] = 0;
    pat_hdr_occ[idx0] = 1u;
    return 0;
}

static void pat_bank_seed_factory_if_empty(pattern_t *scratch)
{
    uint8_t i;
    int any = 0;
    pat_bank_refresh_cache();
    for (i = 0; i < PAT_BANK_COUNT; i++) {
        if (pat_hdr_occ[i]) { any = 1; break; }
    }
    if (any) return;
    /* First boot with empty pattern bank: seed the 4 factory grooves into slots 01..04! */
    for (i = 0; i < (uint8_t)N_FACTORY_PATS; i++) {
        flare_load_factory(scratch, (int)i);
        (void)pat_bank_store(i, scratch, scratch->name);
    }
}
