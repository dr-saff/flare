/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
/* 16-slot OTA-safe Flash Pattern Bank in PLAT_XDATA1 (0xE5000..0xF4FFF).
 * Strictly keeps bytes 0xF00..0xF07 of every 4 KiB sector erased (0xFF) per plat.h.
 * Included from flare/app.c after state.h and flare_store_buf[4096] are defined. */
#pragma once

#define PAT_BANK_COUNT   16u
#define PAT_BANK_BASE    0xE5000u  /* PLAT_XDATA1_LO */
#define PAT_SLOT_MAX     3840u     /* 0x000..0xEFF (< 0xF00 XDATA1 guard!) */
#define PAT_SLOT_MAGIC   0x37504C46u /* "FLP7" */
#define PAT_NAME_MAX     11u       /* 11 chars + NUL (matches pattern_t.name[12]) */

typedef struct {
    uint32_t magic;
    uint32_t crc32;
    uint16_t total_len;
    uint16_t n_steps;
    uint16_t n_locks;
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

static pat_slot_hdr_t pat_hdr_cache[PAT_BANK_COUNT];
static uint8_t        pat_hdr_occ[PAT_BANK_COUNT];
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

static inline uint32_t pat_slot_addr(uint8_t idx0)
{
    return PAT_BANK_BASE + (uint32_t)idx0 * 0x1000u;
}

static uint32_t pat_pack_to_buf(uint8_t *dst, uint32_t max_len, const pattern_t *p, const char *name_override)
{
    pat_slot_blob_t *b = (pat_slot_blob_t *)(void *)dst;
    uint32_t off = (uint32_t)sizeof(pat_slot_blob_t);
    uint16_t ns = 0u, nl = 0u;
    int l, s;
    uint32_t i;
    if (max_len < off) return 0u;
    memset(&b->hdr, 0, sizeof(b->hdr));
    b->hdr.magic = PAT_SLOT_MAGIC;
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

static int pat_unpack_from_buf(const uint8_t *src, uint32_t len, pattern_t *p)
{
    if (len < (uint32_t)sizeof(pat_slot_blob_t) || len > PAT_SLOT_MAX) return -1;
    const pat_slot_blob_t *b = (const pat_slot_blob_t *)(const void *)src;
    if (b->hdr.magic != PAT_SLOT_MAGIC) return -1;
    if (b->hdr.total_len < (uint16_t)sizeof(pat_slot_blob_t) || b->hdr.total_len > len) return -1;
    if (pat_crc32(src + 8u, (uint32_t)b->hdr.total_len - 8u) != b->hdr.crc32) return -1;
    {
        uint32_t off = (uint32_t)sizeof(pat_slot_blob_t);
        uint32_t i;
        int l, s;
        flare_load_init(p);
        memcpy(p->name, b->hdr.name, sizeof(p->name));
        p->name[PAT_NAME_MAX] = 0;
        memcpy(p->trk, b->trk, sizeof(p->trk));
        p->fx = b->fx;
        memcpy(p->bus_len, b->bus_len, sizeof(p->bus_len));
        for (l = 0; l < N_TRACKS; l++) {
            track_cfg_t *t = &p->trk[l];
            if (t->machine >= N_MCH)       t->machine   = MCH_SAMPLE;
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
        for (i = 0; i < b->hdr.n_steps && off + sizeof(pat_packed_step_t) <= b->hdr.total_len; i++) {
            pat_packed_step_t ps;
            memcpy(&ps, src + off, sizeof(ps));
            off += (uint32_t)sizeof(ps);
            uint8_t lane = (uint8_t)(ps.lane_step >> 7);
            uint8_t step = (uint8_t)(ps.lane_step & 127u);
            if (lane < N_BUS) p->steps[lane][step] = ps.st;
        }
        for (i = 0; i < b->hdr.n_locks && off + sizeof(plock_t) <= b->hdr.total_len && i < MAX_PLOCKS; i++) {
            memcpy(&p->locks[i], src + off, sizeof(plock_t));
            off += (uint32_t)sizeof(plock_t);
        }
        plock_rebuild_index(p);
    }
    return 0;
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
    uint8_t idx;
    for (idx = 0; idx < PAT_BANK_COUNT; idx++) {
        pat_slot_hdr_t h;
        if (pat_flash_read(pat_slot_addr(idx), &h, (uint32_t)sizeof(h)) == 0 &&
            h.magic == PAT_SLOT_MAGIC &&
            h.total_len >= (uint16_t)sizeof(pat_slot_blob_t) &&
            h.total_len <= PAT_SLOT_MAX) {
            pat_hdr_cache[idx] = h;
            pat_hdr_cache[idx].name[PAT_NAME_MAX] = 0;
            pat_hdr_occ[idx] = 1u;
        } else {
            memset(&pat_hdr_cache[idx], 0, sizeof(pat_hdr_cache[idx]));
            pat_hdr_occ[idx] = 0u;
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

static int pat_slot_is_erased(uint32_t addr, uint32_t len)
{
    const uint8_t *p = plat_data(addr);
    uint32_t i;
    if (!p) return 0;
    for (i = 0; i < len; i++) if (p[i] != 0xFFu) return 0;
    return 1;
}

static int pat_bank_store(uint8_t idx0, const pattern_t *p, const char *name_override)
{
    if (idx0 >= PAT_BANK_COUNT) return -1;
    uint32_t len = pat_pack_to_buf(flare_store_buf, PAT_SLOT_MAX, p, name_override);
    if (len == 0u || len > PAT_SLOT_MAX) return -1;
    uint32_t addr = pat_slot_addr(idx0);
    int need_erase = !pat_slot_is_erased(addr, len);
    if (need_erase) {
        flash_mute_begin();
        if (plat_data_erase(addr) != 0) { flash_mute_end(); return -1; }
    }
    int rc = flash_write_paced(addr, flare_store_buf, len);
    if (need_erase) flash_mute_end();
    if (rc != 0) return -1;
    memcpy(&pat_hdr_cache[idx0], flare_store_buf, sizeof(pat_slot_hdr_t));
    pat_hdr_cache[idx0].name[PAT_NAME_MAX] = 0;
    pat_hdr_occ[idx0] = 1u;
    pat_hdr_cached = 1u;
    return 0;
}

static int pat_bank_load(uint8_t idx0, pattern_t *p)
{
    pat_slot_hdr_t h;
    if (!pat_bank_read_hdr(idx0, &h)) return -1;
    if (pat_flash_read(pat_slot_addr(idx0), flare_store_buf, h.total_len) != 0) return -1;
    return pat_unpack_from_buf(flare_store_buf, h.total_len, p);
}

static int pat_bank_clear(uint8_t idx0)
{
    if (idx0 >= PAT_BANK_COUNT) return -1;
    flash_mute_begin();
    int rc = plat_data_erase(pat_slot_addr(idx0));
    flash_mute_end();
    if (rc != 0) return -1;
    memset(&pat_hdr_cache[idx0], 0, sizeof(pat_hdr_cache[idx0]));
    pat_hdr_occ[idx0] = 0u;
    return 0;
}

static int pat_bank_rename(uint8_t idx0, const char *new_name)
{
    pat_slot_hdr_t h;
    if (!pat_bank_read_hdr(idx0, &h)) return -1;
    if (pat_flash_read(pat_slot_addr(idx0), flare_store_buf, h.total_len) != 0) return -1;
    pat_slot_blob_t *b = (pat_slot_blob_t *)(void *)flare_store_buf;
    if (b->hdr.magic != PAT_SLOT_MAGIC) return -1;
    {
        uint32_t k = 0u;
        while (k < PAT_NAME_MAX && new_name[k]) { b->hdr.name[k] = new_name[k]; k++; }
        while (k > 0u && b->hdr.name[k - 1u] == ' ') k--;
        b->hdr.name[k] = 0;
        if (k == 0u) memcpy(b->hdr.name, "UNTITLED", 9);
    }
    b->hdr.crc32 = pat_crc32(flare_store_buf + 8u, (uint32_t)b->hdr.total_len - 8u);
    uint32_t addr = pat_slot_addr(idx0);
    flash_mute_begin();
    if (plat_data_erase(addr) != 0) { flash_mute_end(); return -1; }
    int rc = flash_write_paced(addr, flare_store_buf, b->hdr.total_len);
    flash_mute_end();
    if (rc != 0) return -1;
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
