/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "FLARE"
#define APP_SPLASH_RGB RGB(255, 107, 0)
#define APP_SPLASH
#define APP_BIG_FONT FONT_M
#define APP_FONT_CACHE 1536u
#define APP_FONT_CACHE_BITS 6
#define APP_BLOCK 256u                   /* 5.8 ms at 44.1 kHz */
#define APP_CANVAS_PX (240u * 240u)
#define APP_CANVAS_8BIT 1
#define APP_SINGLE_PALETTE 1

/* Flash store: active pattern+kit, panel calibration, global settings (3 ping-pong pairs: 0x97000..0x9CFFF) */
enum { OBJ_STATE, OBJ_PANEL, OBJ_GLO, OBJ_NOBJ };
#define APP_STORE_MAP         {0x97000u, 0x99000u, 0x9B000u}
#define APP_STORE_PAYLOAD_MAX 3584u
#define APP_STORE_BUF         flare_store_buf
#define APP_STORE_BUF_OFF     0u

/* Factory CC0 44.1 kHz IMA-ADPCM sample bank (0xAC000..0xDFFFF = 52 sectors = 212,992 B, outside app Flash) */
#define APP_RES_BASE    0xAC000u
#define APP_RES_SECTORS 52u

/* USB backup/restore (required by FM1B_RES) */
#define APP_BACKUP_OBJS    {OBJ_STATE, OBJ_GLO}
#define APP_BACKUP_MAGIC   0x4B424C46u /* "FLBK" */
#define APP_BACKUP_VERSION 1u
#define APP_BACKUP_WHAT    "replaces saved Flare pattern & kit"
#define APP_BACKUP_BUF     flare_store_buf
int  app_backup_playing(void);
void app_backup_flush(void);
void app_backup_hold(int on);
void app_backup_restored(void);

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

#define APP_BATTERY_RAW
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
