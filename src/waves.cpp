#include "waves.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <math.h>

static uint16_t *buf = nullptr;
static lv_image_dsc_t dsc;

static uint16_t mix565(uint32_t bg, uint32_t line, float a) {
    auto ch = [&](int shift) {
        float b = (bg >> shift) & 0xFF, l = (line >> shift) & 0xFF;
        return b + (l - b) * a;
    };
    return (uint16_t)((int)(ch(16) * 31 / 255 + 0.5f) << 11 | (int)(ch(8) * 63 / 255 + 0.5f) << 5 | (int)(ch(0) * 31 / 255 + 0.5f));
}

const lv_image_dsc_t *waves_draw(int w, int h, uint32_t bg, uint32_t line, int strength) {
    if (!buf) buf = (uint16_t *)heap_caps_malloc(w * h * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return nullptr;

    // Shades from the background to a full line, for smooth edges
    static const int STEPS = 16;
    uint16_t shade[STEPS + 1];
    for (int i = 0; i <= STEPS; i++) shade[i] = mix565(bg, line, i / (float)STEPS * strength / 255);
    for (int i = 0; i < w * h; i++) buf[i] = shade[0];

    // Each line is two sine waves added together, shifting a little from one line to
    // the next. Written for 480 px high, scaled to the screen.
    const float s = h / 480.0f, half = 0.65f * s;
    for (int k = -2; k < 34; k++) {
        float n = k * 1.5f;
        for (int x = 0; x < w; x++) {
            float u = x / s, a = u / 118 + n * 0.055f, b = u / 61 - n * 0.09f;
            float y = (n * 13 - 60 + 34 * sinf(a) + 20 * sinf(b) + u * 0.06f) * s;
            float slope = 34.0f / 118 * cosf(a) + 20.0f / 61 * cosf(b) + 0.06f;
            float t = half * sqrtf(1 + slope * slope);   // same thickness however steep
            for (int j = (int)floorf(y - t); j <= (int)floorf(y + t); j++) {
                if (j < 0 || j >= h) continue;
                float cover = fminf(y + t, j + 1) - fmaxf(y - t, j);
                buf[j * w + x] = shade[(int)(LV_CLAMP(0.0f, cover, 1.0f) * STEPS + 0.5f)];
            }
        }
    }

    memset(&dsc, 0, sizeof(dsc));
    dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    dsc.header.w = w;
    dsc.header.h = h;
    dsc.header.stride = w * 2;
    dsc.data_size = w * h * 2;
    dsc.data = (const uint8_t *)buf;
    return &dsc;
}
