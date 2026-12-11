#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
void SystemFSInit(void);
void *GetFsObj(void);

/* OP-018: filesystem readiness contract (single mount authority is SystemFs.c). */
bool SystemFSIsReady(void);
int SystemFSFormat(void);
#ifdef __cplusplus
}
#endif

#define FS_FLASH_PATH        "/"
#define FS_LVGL_FLASH_PATH   "A:"

#define FS_SYSTEM_PATH       "System"
#define FS_FONTS_PATH        "fonts"

