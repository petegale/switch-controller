// Minimal LVGL 9 config. Anything not set here uses LVGL's defaults.
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16

// LVGL's objects live in a 2 MB pool in PSRAM, leaving the small internal memory
// for Wi-Fi (the setup page) and Bluetooth (the battery monitor). Draw buffers are
// still internal (board.cpp), so drawing speed is unchanged.
#define LV_USE_STDLIB_MALLOC  LV_STDLIB_BUILTIN
#define LV_MEM_SIZE           (2 * 1024 * 1024)
#define LV_MEM_POOL_INCLUDE   <esp_heap_caps.h>
#define LV_MEM_POOL_ALLOC(size) heap_caps_malloc(size, MALLOC_CAP_SPIRAM)
#define LV_USE_STDLIB_STRING  LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

#define LV_DEF_REFR_PERIOD 20

// Switch labels use the panel_font_*.c files (Montserrat + lightbulb).
// Built-in fonts are only for headers and the layout name pop-up.
// 20 and 28 are used on the 4.3B (headings, gear); 24 and 36 on the 5B.
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_22 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_36 1
#define LV_FONT_MONTSERRAT_44 1
#define LV_FONT_DEFAULT &lv_font_montserrat_20

#define LV_USE_LOG 0

// QR codes on the circuit setup panel (join the Wi-Fi, open the page)
#define LV_USE_QRCODE 1

#endif
