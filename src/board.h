#pragma once
#include <lvgl.h>
#include <stdint.h>

// Waveshare ESP32-S3-Touch-LCD-4.3B (800x480) or -5B (1024x600) bring-up:
// RGB LCD, GT911 touch, CH422G expander. The PlatformIO environment picks the board.
// Sets up LVGL's display and touch input. Call once from setup().
void board_init();

// Turns the backlight off after timeout_ms with no touch. The next touch only wakes
// the screen, so a switch can't be pressed by accident in the dark. Call from loop().
void board_check_sleep(uint32_t timeout_ms);

// Wake the screen without a touch (a circuit went into fault or a unit was lost),
// and restart the sleep countdown so it stays lit for a full period.
void board_wake();

// Backlight off for a firmware update (writing flash makes the picture flicker).
void board_dark();

// Drawing speed, for the telnet "swipetest" command
void board_perf_reset();
void board_perf_report();

// Sees every touch before LVGL does; returns true while it has taken the finger over
// (a page swipe), so LVGL sees no touch
typedef bool (*board_touch_hook_t)(lv_indev_t *indev, bool down, int x, int y);
void board_set_touch_hook(board_touch_hook_t hook);

// The board's clock chip (kept running by its coin cell): UTC seconds, or 0 if it has
// stopped or was never set
uint32_t board_rtc_read();
void board_rtc_write(uint32_t epoch);
// 1 if the clock chip says its clock has stopped (coin cell flat or missing), 0 if it's
// been running, -1 if the chip didn't answer
int board_rtc_stopped();

// The picture on the screen now, a row at a time from the top left; nullptr if it's rotated
uint16_t *board_frame();
