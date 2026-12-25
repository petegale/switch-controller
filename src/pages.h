#pragma once
#include <lvgl.h>
#include <stdint.h>

// The battery and tanks pages (swipe left from the switches), and the history chart
// that opens from a tile. The chart follows the sensor hub's 4.3B display: columns of
// hourly, daily or monthly means, a rate-of-change line on its own axis, drag across
// it to read a column, and ◀ ▶ to page half a screen through time.

// Fonts and screen size, from ui.cpp; call once before pages_build.
void pages_init(const lv_font_t *small, const lv_font_t *heading, const lv_font_t *text,
                const lv_font_t *big, const lv_font_t *value_s, const lv_font_t *value_l, int w, int h);
void pages_palette(bool night, uint32_t bg, uint32_t card, uint32_t panel, uint32_t line, uint32_t text,
                   uint32_t label, uint32_t accent, uint32_t alert,
                   uint32_t alarm_text, uint32_t trough, uint32_t rate);
void pages_build(lv_obj_t *battery_page, lv_obj_t *tanks_page, int top, int side, int bottom, int gap);   // margins and gap
void pages_refresh();   // live values; twice a second

void chart_open(int metric);
bool chart_is_open();
void chart_close();

// ---- Defined in main.cpp ----
struct TankInfo {
    uint8_t type, instance;
    float level;         // %
    float capacity_l;    // 0 if not known
    int slot;            // history metric slot, -1 if none
    char name[24];
};
int boat_tanks(TankInfo *out, int max);   // tanks heard recently, sorted
bool boat_battery_set_up();               // a BMV key is saved, or test data is on
lv_obj_t *ui_main_screen();
