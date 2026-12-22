#pragma once
#include <lvgl.h>
#include <stdint.h>

// The faint wave lines behind everything: one picture the size of the screen, drawn
// once in PSRAM and again when night mode changes. Colours are 0xRRGGBB; strength is
// how much of the line colour shows, 0-255. Returns nullptr if there's no memory for
// it: the background is then plain.
const lv_image_dsc_t *waves_draw(int w, int h, uint32_t bg, uint32_t line, int strength);
