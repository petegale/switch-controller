#pragma once
#include <stdint.h>
#define LV_SYMBOL_WARNING "!"
struct lv_timer_t {};
struct lv_indev_t {};
struct lv_font_t {};
struct lv_obj_t {};
typedef void (*lv_timer_cb_t)(lv_timer_t *);
inline lv_timer_t *lv_timer_create(lv_timer_cb_t, int, void *) { return 0; }
inline void lv_timer_delete(lv_timer_t *) {}
inline void lv_refr_now(void *) {}
inline void *lv_screen_active() { return 0; }
inline void lv_obj_invalidate(void *) {}
inline void lv_display_trigger_activity(void *) {}
void lv_timer_handler();
