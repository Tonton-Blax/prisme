#pragma once
#include "plat.h"
#define APP_NAME "PRISME"
#define APP_SPLASH_RGB RGB(255, 169, 42)
#define APP_SPLASH
#define APP_CANVAS_PX (240u * 64u)
#define APP_BLOCK 128u
#define APP_TOUCH
#define APP_HOST_EXPECT
#define APP_HOST_CMD
enum { OBJ_BANK, OBJ_PANEL, OBJ_BLE, OBJ_NOBJ };
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u}
void app_splash(void);
void app_init(void);
void app_render(int32_t *, uint32_t, uint32_t);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *, const char *);
int app_expect(const char *, int *);
