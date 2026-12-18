#pragma once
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
