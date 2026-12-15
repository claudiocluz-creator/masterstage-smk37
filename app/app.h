/* SPDX-License-Identifier: MPL-2.0
 * Erik37: Copyright (C) 2026 M. Geisler (genkigenki/makkuro) */
/* Erik37: a grand piano for the M-Vave SMK-37 (and the FM-1), on fm1-base. This header is the app's half of the contract with the
 * platform (base/device/unity.c, base/host/plat_host.c). */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "Master Stage"
#define APP_SPLASH_RGB RGB(201, 164, 92)
#define APP_TAGLINE "SMK-37 Pro Stage"
#ifndef APP_VERSION
#define APP_VERSION "1.3"                /* (tools/build.py --release passes its own) */
#endif
#define APP_BLOCK 256u                   /* frames per audio half: 5.8 ms; the keys are read every 64 frames */
#define APP_CANVAS_PX (240u * 48u)       /* fm1-base's canvas (its own screens): the pool goes to Erik37's frame */
#define APP_BIG_FONT FONT_M              /* fm1-base's splash and panel screens: L's 20 KB go to the sound */
#define APP_SPLASH                       /* the first screen: Erik37's own (the boot animation starts after it) */
void app_splash(void);
#define APP_OVERLOAD                     /* the render over 90 % of its time: the quietest released notes go */
void app_overload(void);
#define APP_GAIN(m) ((m) * (m) >> 12)

/* the store: the settings, the panel calibration (the platform's), user presets, 16-pad setlists, BLE and 16 User Patches;
 * the SMK-37 build puts them in its own window (FL_DATA, 0x9D000..0xAEFFF, by number: the numbers stay) */
enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_PRESETS, OBJ_SETLIST, OBJ_BLE, OBJ_USER_PATCHES, OBJ_FM_DRUMKIT, OBJ_NOBJ };
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u, 0xD8000u, 0xDA000u, 0xD6000u, 0xD4000u}
#define APP_BLE_AT_BOOT (stage_ble_at_boot())
int stage_ble_at_boot(void);
#define APP_SYSEX
int app_sysex(const uint8_t *p, uint32_t n);
#define APP_TICK
void app_tick(void);
#if !BOARD_SMK37
#define APP_TOUCH                        /* the FM-1's keys: velocity (lib/touch.h) */
#endif

/* the contract: the platform calls these */
void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

#ifdef PLAT_HOST
#define APP_HOST_EXPECT                  /* the host simulator's checks (tests/ *.txt): page, tone, room, voices ... */
int app_expect(const char *what, int *got);
#endif
