#include "board.h"
#include "net.h"
#include <Arduino.h>
#include <Wire.h>
#include <lvgl.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_heap_caps.h>

// ---- Screen size and timings ----
// Two Waveshare boards with the same pins and IO expander; only the panel differs.
// The PlatformIO environment picks one (BOARD_LCD_5B is set by the [env:lcd_5b] build).
// Timings are from Waveshare's ESP32_Display_Panel board files.
#if defined(BOARD_LCD_5B)
// ESP32-S3-Touch-LCD-5B: 1024 x 600
#define LCD_W 1024
#define LCD_H 600
#define LCD_PCLK_HZ (21 * 1000 * 1000)
#define LCD_HPW 24
#define LCD_HBP 160
#define LCD_HFP 160
#define LCD_VPW 2
#define LCD_VBP 23
#define LCD_VFP 12
#else
// ESP32-S3-Touch-LCD-4.3B: 800 x 480
#define LCD_W 800
#define LCD_H 480
#define LCD_PCLK_HZ (16 * 1000 * 1000)
#define LCD_HPW 4
#define LCD_HBP 8
#define LCD_HFP 8
#define LCD_VPW 4
#define LCD_VBP 8
#define LCD_VFP 8
#endif

// ---- Pins (identical on the 4.3B and 5B) ----
#define PIN_HSYNC 46
#define PIN_VSYNC 3
#define PIN_DE    5
#define PIN_PCLK  7
// RGB565 data lines in order: B3-B7, G2-G7, R3-R7
static const int DATA_PINS[16] = {
    14, 38, 18, 17, 10,         // B3..B7
    39, 0, 45, 48, 47, 21,      // G2..G7
    1, 2, 42, 41, 40,           // R3..R7
};

#define PIN_SDA    8
#define PIN_SCL    9
#define PIN_TP_INT 4

// CH422G uses fixed I2C addresses per function
#define CH422G_MODE 0x24
#define CH422G_OUT  0x38
// Output bits: EXIO1 = touch reset, EXIO2 = backlight, EXIO3 = LCD reset
#define EXIO_TP_RST (1 << 1)
#define EXIO_BL     (1 << 2)
#define EXIO_LCD_RST (1 << 3)

#define GT911_ADDR 0x5D

static esp_lcd_panel_handle_t panel = nullptr;

// ---------- CH422G ----------
static bool ch422g_write(uint8_t addr, uint8_t val) {
    Wire.beginTransmission(addr);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

// Reset the touch controller so it comes up on address 0x5D, and turn on the backlight.
static void expander_and_touch_reset() {
    ch422g_write(CH422G_MODE, 0x01);                          // IO pins as outputs
    ch422g_write(CH422G_OUT, EXIO_BL | EXIO_LCD_RST | (1 << 5)); // touch held in reset
    delay(100);
    pinMode(PIN_TP_INT, OUTPUT);
    digitalWrite(PIN_TP_INT, LOW);                            // INT low at reset -> 0x5D
    delay(100);
    ch422g_write(CH422G_OUT, EXIO_BL | EXIO_LCD_RST | (1 << 5) | EXIO_TP_RST);
    delay(200);
    pinMode(PIN_TP_INT, INPUT);
}

// ---------- Backlight and sleep ----------
static bool asleep = false;    // backlight off, waiting for a touch
static bool lightWanted = true, lightSet = true;   // lightSet: the expander took the last message
static bool swallow = false;   // the touch that woke the screen: ignore it until the finger lifts

// If the message to the expander fails, board_check_sleep() keeps trying
static void set_backlight(bool on) {
    lightWanted = on;
    lightSet = ch422g_write(CH422G_OUT, (on ? EXIO_BL : 0) | EXIO_LCD_RST | (1 << 5) | EXIO_TP_RST);
}

void board_dark() { asleep = true; set_backlight(false); }   // board_wake lights it again

// Light the screen. It counts as asleep until the backlight is known to be on: otherwise
// touches would switch circuits nobody can see.
static bool wake(const char *why) {
    set_backlight(true);
    if (!lightSet) return false;
    asleep = false;
    lv_display_trigger_activity(NULL);   // restarts the sleep countdown
    Log.printf("Screen awake%s\n", why);
    return true;
}

static void relight() {
    if (asleep && lightWanted) wake("");
    else set_backlight(lightWanted);
}

void board_wake() {
    lv_display_trigger_activity(NULL);   // restarts the sleep countdown
    if (!asleep) return;
    wake(" (alert)");
}

void board_check_sleep(uint32_t timeout_ms) {
    static uint32_t triedAt = 0;
    if (!lightSet && millis() - triedAt >= 200) {
        triedAt = millis();
        relight();
    }
    if (!asleep && lv_display_get_inactive_time(NULL) > timeout_ms) {
        asleep = true;
        set_backlight(false);
        Log.println("Screen asleep");
    }
}

// ---------- GT911 ----------
static bool gt911_read_reg(uint16_t reg, uint8_t *buf, size_t len) {
    Wire.beginTransmission(GT911_ADDR);
    Wire.write(reg >> 8);
    Wire.write(reg & 0xFF);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(GT911_ADDR, len) != len) return false;
    for (size_t i = 0; i < len; i++) buf[i] = Wire.read();
    return true;
}

static void gt911_write_reg(uint16_t reg, uint8_t val) {
    Wire.beginTransmission(GT911_ADDR);
    Wire.write(reg >> 8);
    Wire.write(reg & 0xFF);
    Wire.write(val);
    Wire.endTransmission();
}

static board_touch_hook_t touch_hook = nullptr;
void board_set_touch_hook(board_touch_hook_t hook) { touch_hook = hook; }

// The touch chip has stopped answering: reset it, as at start-up. Otherwise the screen would
// look normal but ignore every touch until its power was cycled.
static void recover_touch(bool ok) {
    static uint32_t failedFrom = 0, triedAt = 0;
    static int fails = 0;
    static bool lost = false;
    uint32_t now = millis();
    if (ok) {
        if (lost) Log.println("Touch working again");
        lost = false;
        fails = 0;
        return;
    }
    if (!fails++) failedFrom = now;
    // 20 failed reads in a row over 2 s; then again every 10 s
    if (fails < 20 || now - failedFrom < 2000 || (lost && now - triedAt < 10000)) return;
    Log.println("Touch not answering: resetting it");
    lost = true;
    expander_and_touch_reset();   // takes 0.4 s
    relight();   // the reset turned it on
    triedAt = millis();
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    static bool pressed = false;
    static int16_t lx = 0, ly = 0;

    uint8_t status;
    uint8_t p[4];
    bool ok = gt911_read_reg(0x814E, &status, 1);
    bool touched = ok && (status & 0x80) && (status & 0x0F);
    bool placed = touched && gt911_read_reg(0x8150, p, 4);
    recover_touch(ok && placed == touched);
    if (!ok) {
        pressed = false;   // a failed read could hide the finger lifting: don't leave it pressed
    } else if (status & 0x80) {
        if (touched) {
            // Only a touch if its position was read: the last one is where something else was
            // pressed. The chip keeps the reading until it's cleared, so the next look gets it.
            if (placed) {
                lx = p[0] | (p[1] << 8);
                ly = p[2] | (p[3] << 8);
                pressed = true;
                gt911_write_reg(0x814E, 0);   // clear "buffer ready"
            }
        } else {
            pressed = false;
            gt911_write_reg(0x814E, 0);
        }
    }
    data->point.x = lx;
    data->point.y = ly;

    // A touch while asleep only wakes the screen; it doesn't press anything.
    if (asleep && pressed) {
        swallow = true;
        if (lightSet) wake("");   // if that fails, board_check_sleep() keeps trying
    }
    if (swallow && !pressed) swallow = false;
    bool down = pressed && !asleep && !swallow;
    // A page swipe takes the finger over: LVGL then sees no touch until it lifts
    if (touch_hook && touch_hook(indev, down, lx, ly)) down = false;
    data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// ---------- LCD ----------
// The LCD driver refills two small buffers in turn, choosing which by counting. Saving to flash
// can make it miss a turn, and it never puts the count right: strips at the left edge then show
// the wrong lines until a restart. So start the count again at each frame, where it is always
// even when in step. The count is private to the driver (esp_rgb_panel_t.bb_eof_count in the
// framework pinned in platformio.ini), so it's left alone unless it first behaves as expected.
static const int BOUNCE_LINES = 10;
static const size_t EOF_COUNT_AT = 0x120;

static bool IRAM_ATTR on_vsync(esp_lcd_panel_handle_t p, const esp_lcd_rgb_panel_event_data_t *, void *) {
    static uint32_t last = 0;
    static int good = 0;
    volatile uint32_t *count = (volatile uint32_t *)((uint8_t *)p + EOF_COUNT_AT);
    uint32_t c = *count;
    if (good < 5) {   // one frame's worth more each time, five times running: it is the count
        good = c - last == LCD_H / BOUNCE_LINES ? good + 1 : 0;
        last = c;
        return false;
    }
    *count = 0;
    return false;
}

static void lcd_init() {
    esp_lcd_rgb_panel_config_t cfg = {};
    cfg.clk_src = LCD_CLK_SRC_DEFAULT;
    cfg.timings.pclk_hz = LCD_PCLK_HZ;
    cfg.timings.h_res = LCD_W;
    cfg.timings.v_res = LCD_H;
    cfg.timings.hsync_pulse_width = LCD_HPW;
    cfg.timings.hsync_back_porch = LCD_HBP;
    cfg.timings.hsync_front_porch = LCD_HFP;
    cfg.timings.vsync_pulse_width = LCD_VPW;
    cfg.timings.vsync_back_porch = LCD_VBP;
    cfg.timings.vsync_front_porch = LCD_VFP;
    cfg.timings.flags.pclk_active_neg = 1;
    cfg.data_width = 16;
    cfg.bits_per_pixel = 16;
    cfg.num_fbs = 1;
    cfg.bounce_buffer_size_px = LCD_W * BOUNCE_LINES;   // keeps the picture stable while PSRAM is busy
    cfg.dma_burst_size = 64;
    cfg.hsync_gpio_num = PIN_HSYNC;
    cfg.vsync_gpio_num = PIN_VSYNC;
    cfg.de_gpio_num = PIN_DE;
    cfg.pclk_gpio_num = PIN_PCLK;
    cfg.disp_gpio_num = -1;
    for (int i = 0; i < 16; i++) cfg.data_gpio_nums[i] = DATA_PINS[i];
    cfg.flags.fb_in_psram = 1;

    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&cfg, &panel));
    esp_lcd_rgb_panel_event_callbacks_t cbs = {};
    cbs.on_vsync = on_vsync;
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(panel, &cbs, NULL));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
}

static uint16_t perf_each[40];   // each frame, in tenths of a ms
static uint32_t perf_frames, perf_draw_us, perf_flush_us, perf_max_us, perf_start_us, perf_from_ms;
static uint8_t *rot_buf = nullptr;   // used when a portrait layout rotates the screen

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    lv_display_rotation_t rot = lv_display_get_rotation(disp);
    lv_area_t a = *area;
    if (rot != LV_DISPLAY_ROTATION_0) {
        lv_color_format_t cf = lv_display_get_color_format(disp);
        int32_t w = lv_area_get_width(area);
        int32_t h = lv_area_get_height(area);
        lv_display_rotate_area(disp, &a);
        lv_draw_sw_rotate(px, rot_buf, w, h,
                          lv_draw_buf_width_to_stride(w, cf),
                          lv_draw_buf_width_to_stride(lv_area_get_width(&a), cf),
                          rot, cf);
        px = rot_buf;
    }
    // For RGB panels this copies into the frame buffer, and has finished when it returns
    uint32_t t0 = micros();
    esp_lcd_panel_draw_bitmap(panel, a.x1, a.y1, a.x2 + 1, a.y2 + 1, px);
    perf_flush_us += micros() - t0;
    lv_display_flush_ready(disp);
}

uint16_t *board_frame() {
    static void *fb = nullptr;
    if (lv_display_get_rotation(NULL) != LV_DISPLAY_ROTATION_0) return nullptr;
    if (!fb && esp_lcd_rgb_panel_get_frame_buffer(panel, 1, &fb) != ESP_OK) fb = nullptr;
    return (uint16_t *)fb;
}

static uint32_t tick_cb() { return millis(); }

// ---------- Drawing speed (telnet "swipetest" and "pagetest") ----------
static void perf_cb(lv_event_t *e) {
    uint32_t now = micros();
    if (lv_event_get_code(e) == LV_EVENT_REFR_START) { perf_start_us = now; return; }
    if (!perf_start_us) return;
    uint32_t t = now - perf_start_us;
    perf_start_us = 0;
    if (perf_frames < 40) perf_each[perf_frames] = (uint16_t)LV_MIN(t / 100, 65535);
    perf_frames++;
    perf_draw_us += t;
    if (t > perf_max_us) perf_max_us = t;
}
void board_perf_reset() { perf_frames = perf_draw_us = perf_flush_us = perf_max_us = 0; perf_from_ms = millis(); }
void board_perf_report() {
    uint32_t ms = millis() - perf_from_ms;
    if (!perf_frames) { Log.println("No frames drawn"); return; }
    Log.printf("%u frames in %u ms; per frame %.1f ms (copy to screen %.1f ms), slowest %.1f ms\n",
               perf_frames, ms, perf_draw_us / 1000.0f / perf_frames,
               perf_flush_us / 1000.0f / perf_frames, perf_max_us / 1000.0f);
    char line[300]; int n = 0;
    for (uint32_t i = 0; i < perf_frames && i < 40 && n < 280; i++) n += snprintf(line + n, sizeof(line) - n, "%u ", perf_each[i] / 10);
    Log.printf("  each frame (ms): %s\n", line);
}

void board_init() {
    Wire.begin(PIN_SDA, PIN_SCL, 400000);
    lcd_init();
    expander_and_touch_reset();

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp = lv_display_create(LCD_W, LCD_H);
    // One draw buffer in fast internal RAM, about 64 KB. A second would never be used: flush_cb
    // has finished copying before it returns. Bluetooth needs the memory.
    const size_t buf_px = LCD_W * (32000 / LCD_W);
    const size_t buf_bytes = buf_px * sizeof(uint16_t);
    void *buf = heap_caps_malloc(buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    // Only used if the screen is ever rotated, so it can live in PSRAM
    rot_buf = (uint8_t *)heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM);
    lv_display_set_buffers(disp, buf, NULL, buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_add_event_cb(disp, perf_cb, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(disp, perf_cb, LV_EVENT_REFR_READY, NULL);

    lv_indev_t *touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, touch_read_cb);
    lv_indev_set_long_press_time(touch, 600);   // press and hold a switch for its details
}

// ---------- clock chip ----------
// PCF85063 on the same I2C bus, kept running by the CR927 coin cell. Holds UTC.

static const uint8_t RTC_ADDR = 0x51;
static uint8_t bcd(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }
static uint8_t to_bcd(uint8_t v) { return (uint8_t)((v / 10) << 4 | (v % 10)); }

int board_rtc_stopped() {
    Wire.beginTransmission(RTC_ADDR);
    Wire.write(0x04);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(RTC_ADDR, (uint8_t)1) != 1) return -1;
    return Wire.read() >> 7;
}

uint32_t board_rtc_read() {
    Wire.beginTransmission(RTC_ADDR);
    Wire.write(0x04);
    if (Wire.endTransmission(false) != 0) return 0;
    if (Wire.requestFrom(RTC_ADDR, (uint8_t)7) != 7) return 0;
    uint8_t r[7];
    for (int i = 0; i < 7; i++) r[i] = Wire.read();
    if (r[0] & 0x80) return 0;   // the clock stopped (no coin cell, or never set): not trustworthy
    int s = bcd(r[0] & 0x7F), mi = bcd(r[1] & 0x7F), h = bcd(r[2] & 0x3F), d = bcd(r[3] & 0x3F);
    int mo = bcd(r[5] & 0x1F), y = 2000 + bcd(r[6]);
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 59) return 0;
    // Days since 1970 from the date (the inverse of days_to_ymd)
    int yy = y - (mo <= 2);
    int era = yy / 400, yoe = yy - era * 400;
    int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    uint32_t days = era * 146097 + doe - 719468;
    return days * 86400UL + h * 3600UL + mi * 60UL + s;
}

void board_rtc_write(uint32_t epoch) {
    time_t t = epoch;
    struct tm g;
    gmtime_r(&t, &g);
    Wire.beginTransmission(RTC_ADDR);
    Wire.write(0x04);
    Wire.write(to_bcd(g.tm_sec));   // also clears the "clock stopped" flag
    Wire.write(to_bcd(g.tm_min));
    Wire.write(to_bcd(g.tm_hour));
    Wire.write(to_bcd(g.tm_mday));
    Wire.write(g.tm_wday);
    Wire.write(to_bcd(g.tm_mon + 1));
    Wire.write(to_bcd(g.tm_year - 100));
    Wire.endTransmission();
}
