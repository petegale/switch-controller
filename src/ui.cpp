#include "ui.h"
#include "circuits.h"
#include <lvgl.h>
#include <string.h>

// Landscape switch panel: header bar with a settings gear, lights as 3x3 bulb tiles
// on the left, nav above domestic on the right.
//
// Works on both screens: every size below is written for the 4.3B (800 x 480) and
// scaled from the actual screen height, so the 5B (1024 x 600) gets the same layout
// at 1.25x with bigger fonts.
//
// Brightness: neither board can dim its backlight, so brightness is done in software
// with a dark overlay over the whole screen.
// Night mode: dim red colours throughout.

LV_FONT_DECLARE(panel_font_24);
LV_FONT_DECLARE(panel_font_28);
LV_FONT_DECLARE(panel_font_30);
LV_FONT_DECLARE(panel_font_36);
LV_FONT_DECLARE(panel_font_44);

// Fonts for each screen size
struct Fonts {
    const lv_font_t *light;     // light tile names
    const lv_font_t *text;      // nav and domestic names, settings text
    const lv_font_t *icon;      // the bulb on light tiles
    const lv_font_t *heading;   // group headings, title, "Settings"
    const lv_font_t *gear;      // settings gear in the header
};
static const Fonts FONTS_SMALL = {   // 800 x 480
    &panel_font_24, &panel_font_28, &panel_font_36, &lv_font_montserrat_20, &lv_font_montserrat_28,
};
static const Fonts FONTS_LARGE = {   // 1024 x 600
    &panel_font_30, &panel_font_36, &panel_font_44, &lv_font_montserrat_24, &lv_font_montserrat_36,
};
static const Fonts *F = &FONTS_SMALL;

// ---------- colours ----------

struct Palette {
    uint32_t bg, bar, off, off_text, on, on_text, label, accent;
};
static const Palette DAY = {
    0x0B0F14,   // bg
    0x141A21,   // header bar and settings panel
    0x1E252E,   // switch off
    0xA9B4C0,   // text on an off switch
    0x2FB24C,   // switch on
    0x000000,   // text on an on switch
    0x6F7C8A,   // group headings
    0x2FB24C,   // slider and toggle
};
static const Palette NIGHT = {
    0x000000,
    0x0A0202,
    0x160505,
    0x7A2020,
    0x6B0F0F,
    0xFF5A4A,
    0x5A1818,
    0x8B1A1A,
};

// ---------- spacing ----------
// Written in pixels for the 800 x 480 screen; px() scales them to the real screen.

static int W = 800, H = 480;   // actual screen size, set in ui_create()
static int px(int v) { return (v * H + 240) / 480; }

static int BAR_H;        // header bar                              44
static int M;            // margin round the edge                   20
static int M_TOP;        // gap under the header bar                12
static int G;            // gap between buttons                     14
static int SG;           // gap between the nav and domestic groups 18
static int SPLIT;        // gap between the lights and the right    30
static int HH;           // group heading height                    26
static int RIGHT_COL_W;  // wide enough for "Instruments"           194

static void set_spacing() {
    BAR_H = px(44);
    M = px(20);
    M_TOP = px(12);
    G = px(14);
    SG = px(18);
    SPLIT = px(30);
    HH = px(26);
    RIGHT_COL_W = px(194);
    // Any extra width (the 5B is 1024 wide, 1000 after scaling) goes to the light tiles,
    // which leaves the light names and "Instruments" with similar room either side.
}

static const int MIN_BRIGHTNESS = 20;

static const char *BULB = "💡 ";   // 4-byte emoji + space

enum Style { TEXT, ICON_ABOVE };

// ---------- state ----------

static bool state[NUM_CIRCUITS];
static lv_obj_t *btns[NUM_CIRCUITS];
static int brightness = 100;
static bool night = false;

static lv_obj_t *dimmer = nullptr;     // dark overlay for brightness
static lv_obj_t *settings = nullptr;   // settings panel (with backdrop), when open

// Shared styles, so night mode can recolour everything at once
static lv_style_t st_screen, st_bar, st_btn, st_btn_on, st_label, st_card,
                  st_slider_main, st_slider_ind, st_knob;

// ---------- palette ----------

static void apply_palette() {
    const Palette &p = night ? NIGHT : DAY;
    lv_style_set_bg_color(&st_screen, lv_color_hex(p.bg));
    lv_style_set_bg_color(&st_bar, lv_color_hex(p.bar));
    lv_style_set_text_color(&st_bar, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_btn, lv_color_hex(p.off));
    lv_style_set_text_color(&st_btn, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_btn_on, lv_color_hex(p.on));
    lv_style_set_text_color(&st_btn_on, lv_color_hex(p.on_text));
    lv_style_set_text_color(&st_label, lv_color_hex(p.label));
    lv_style_set_bg_color(&st_card, lv_color_hex(p.bar));
    lv_style_set_border_color(&st_card, lv_color_hex(p.off));
    lv_style_set_text_color(&st_card, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_slider_main, lv_color_hex(p.off));
    lv_style_set_bg_color(&st_slider_ind, lv_color_hex(p.accent));
    lv_style_set_bg_color(&st_knob, lv_color_hex(night ? 0xC03A30 : 0xE8EDF2));
    lv_obj_report_style_change(NULL);
}

static void apply_brightness() {
    lv_obj_set_style_bg_opa(dimmer, (lv_opa_t)((100 - brightness) * 255 / 100), 0);
}

static void init_styles() {
    lv_style_init(&st_screen);

    lv_style_init(&st_bar);
    lv_style_set_bg_opa(&st_bar, LV_OPA_COVER);
    lv_style_set_radius(&st_bar, 0);
    lv_style_set_border_width(&st_bar, 0);
    lv_style_set_pad_all(&st_bar, 0);

    lv_style_init(&st_btn);
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_radius(&st_btn, px(10));
    lv_style_set_shadow_width(&st_btn, 0);
    lv_style_set_pad_all(&st_btn, px(4));

    lv_style_init(&st_btn_on);

    lv_style_init(&st_label);

    lv_style_init(&st_card);
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_radius(&st_card, px(14));
    lv_style_set_border_width(&st_card, 2);
    lv_style_set_pad_all(&st_card, px(24));

    lv_style_init(&st_slider_main);
    lv_style_set_bg_opa(&st_slider_main, LV_OPA_COVER);
    lv_style_init(&st_slider_ind);
    lv_style_set_bg_opa(&st_slider_ind, LV_OPA_COVER);
    lv_style_init(&st_knob);
    lv_style_set_bg_opa(&st_knob, LV_OPA_COVER);
    lv_style_set_pad_all(&st_knob, px(10));   // bigger knob, easier to grab
}

// ---------- switches ----------

static void switch_event(lv_event_t *e) {
    lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    state[idx] = lv_obj_has_state(btn, LV_STATE_CHECKED);
    on_switch(idx, state[idx]);
}

static void add_switch(lv_obj_t *scr, int idx, int x, int y, int w, int h,
                       const lv_font_t *font, Style style) {
    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_remove_style_all(btn);
    lv_obj_add_style(btn, &st_btn, 0);
    lv_obj_add_style(btn, &st_btn_on, LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CHECKABLE);
    if (state[idx]) lv_obj_add_state(btn, LV_STATE_CHECKED);

    const char *name = CIRCUITS[idx].name;
    bool has_bulb = strncmp(name, BULB, strlen(BULB)) == 0;

    if (style == ICON_ABOVE && has_bulb) {
        // Bulb on top, name underneath
        lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(btn, px(6), 0);
        lv_obj_t *icon = lv_label_create(btn);
        lv_label_set_text(icon, "💡");
        lv_obj_set_style_text_font(icon, F->icon, 0);
        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, name + strlen(BULB));
        lv_obj_set_style_text_font(lbl, font, 0);
    } else {
        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, name);
        lv_obj_set_style_text_font(lbl, font, 0);
        lv_obj_center(lbl);
    }

    lv_obj_add_event_cb(btn, switch_event, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)idx);
    btns[idx] = btn;
}

static void add_heading(lv_obj_t *scr, const char *text, int x, int y, int w) {
    lv_obj_t *lbl = lv_label_create(scr);
    lv_label_set_text(lbl, text);
    lv_obj_add_style(lbl, &st_label, 0);
    lv_obj_set_style_text_font(lbl, F->heading, 0);
    lv_obj_set_style_text_letter_space(lbl, px(2), 0);
    lv_obj_set_width(lbl, w);
    lv_obj_set_pos(lbl, x + px(2), y);
}

// A group heading and its switches in a grid. Moves y down past it.
static void section(lv_obj_t *scr, Group g, int x, int &y, int w, int cols, int row_h,
                    const lv_font_t *font, Style style) {
    int items[NUM_CIRCUITS], n = 0;
    for (int i = 0; i < NUM_CIRCUITS; i++)
        if (CIRCUITS[i].group == g) items[n++] = i;

    add_heading(scr, GROUP_NAMES[g], x, y, w);
    y += HH;
    const int cw = (w - (cols - 1) * G) / cols;
    const int rows = (n + cols - 1) / cols;
    for (int i = 0; i < n; i++) {
        int r = i / cols, c = i % cols;
        add_switch(scr, items[i], x + c * (cw + G), y + r * (row_h + G), cw, row_h, font, style);
    }
    y += rows * row_h + (rows - 1) * G + SG;
}

// ---------- settings panel ----------

static void close_settings(lv_event_t *e) {
    // Backdrop taps close it; taps on the panel itself don't
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;
    if (settings) {
        lv_obj_delete_async(settings);
        settings = nullptr;
    }
}

static void brightness_event(lv_event_t *e) {
    lv_obj_t *slider = (lv_obj_t *)lv_event_get_target(e);
    brightness = lv_slider_get_value(slider);
    apply_brightness();
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) on_settings_changed(brightness, night);
}

static void night_event(lv_event_t *e) {
    lv_obj_t *sw = (lv_obj_t *)lv_event_get_target(e);
    night = lv_obj_has_state(sw, LV_STATE_CHECKED);
    apply_palette();
    on_settings_changed(brightness, night);
}

static lv_obj_t *settings_row(lv_obj_t *card, const char *text) {
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), px(64));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_right(row, px(18), 0);   // room for the slider knob at 100 %
    lv_obj_t *lbl = lv_label_create(row);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, F->text, 0);
    return row;
}

void ui_open_settings() {
    if (settings) return;

    // Backdrop over the whole screen; tap it to close
    settings = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(settings);
    lv_obj_set_size(settings, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(settings, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(settings, LV_OPA_60, 0);
    lv_obj_add_flag(settings, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(settings, close_settings, LV_EVENT_CLICKED, NULL);

    lv_obj_t *card = lv_obj_create(settings);
    lv_obj_remove_style_all(card);
    lv_obj_add_style(card, &st_card, 0);
    lv_obj_set_size(card, px(560), LV_SIZE_CONTENT);
    lv_obj_center(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, px(12), 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, "Settings");
    lv_obj_add_style(title, &st_label, 0);
    lv_obj_set_style_text_font(title, F->heading, 0);
    lv_obj_set_style_text_letter_space(title, px(2), 0);

    // Brightness
    lv_obj_t *row = settings_row(card, "Brightness");
    lv_obj_t *slider = lv_slider_create(row);
    lv_obj_remove_style_all(slider);
    lv_obj_add_style(slider, &st_slider_main, LV_PART_MAIN);
    lv_obj_add_style(slider, &st_slider_ind, LV_PART_INDICATOR);
    lv_obj_add_style(slider, &st_knob, LV_PART_KNOB);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_size(slider, px(270), px(14));
    lv_obj_set_ext_click_area(slider, px(24));
    lv_slider_set_range(slider, MIN_BRIGHTNESS, 100);
    lv_slider_set_value(slider, brightness, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, brightness_event, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, brightness_event, LV_EVENT_RELEASED, NULL);

    // Night mode
    row = settings_row(card, "Night mode");
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_add_style(sw, &st_slider_main, LV_PART_MAIN);
    lv_obj_add_style(sw, &st_slider_ind, (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_style(sw, &st_knob, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -px(4), LV_PART_KNOB);
    lv_obj_set_size(sw, px(96), px(48));
    if (night) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, night_event, LV_EVENT_VALUE_CHANGED, NULL);

    // Done
    lv_obj_t *done = lv_button_create(card);
    lv_obj_remove_style_all(done);
    lv_obj_add_style(done, &st_btn, 0);
    lv_obj_set_size(done, LV_PCT(100), px(60));
    lv_obj_t *dl = lv_label_create(done);
    lv_label_set_text(dl, "Done");
    lv_obj_set_style_text_font(dl, F->text, 0);
    lv_obj_center(dl);
    lv_obj_add_event_cb(done, [](lv_event_t *) {
        if (settings) { lv_obj_delete_async(settings); settings = nullptr; }
    }, LV_EVENT_CLICKED, NULL);
}

// ---------- the panel ----------

void ui_create(int saved_brightness, bool saved_night) {
    brightness = LV_CLAMP(MIN_BRIGHTNESS, saved_brightness, 100);
    night = saved_night;

    // Size everything for the screen we're on
    W = lv_display_get_horizontal_resolution(NULL);
    H = lv_display_get_vertical_resolution(NULL);
    F = (H >= 600) ? &FONTS_LARGE : &FONTS_SMALL;
    set_spacing();
    init_styles();

    lv_obj_t *scr = lv_screen_active();
    lv_obj_add_style(scr, &st_screen, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Header bar
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_add_style(bar, &st_bar, 0);
    lv_obj_set_size(bar, W, BAR_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, "KELPIE");
    lv_obj_set_style_text_font(title, F->heading, 0);
    lv_obj_set_style_text_letter_space(title, px(4), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, M + px(2), 0);

    lv_obj_t *gear = lv_button_create(bar);
    lv_obj_remove_style_all(gear);
    lv_obj_set_size(gear, px(64), BAR_H);
    lv_obj_align(gear, LV_ALIGN_RIGHT_MID, -(M - px(16)), 0);
    lv_obj_set_ext_click_area(gear, px(8));
    lv_obj_set_style_bg_opa(gear, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(gear, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_t *gl = lv_label_create(gear);
    lv_label_set_text(gl, LV_SYMBOL_SETTINGS);
    lv_obj_set_style_text_font(gl, F->gear, 0);
    lv_obj_center(gl);
    lv_obj_add_event_cb(gear, [](lv_event_t *) { ui_open_settings(); }, LV_EVENT_CLICKED, NULL);

    // Switches
    const int top = BAR_H + M_TOP;
    const int right_w = 2 * RIGHT_COL_W + G;
    const int right_x = W - M - right_w;
    const int left_w = right_x - SPLIT - M;

    // Left: lights, 3 x 3, filling the height
    int y = top;
    const int light_h = (H - top - M - HH - 2 * G) / 3;
    section(scr, LIGHTS, M, y, left_w, 3, light_h, F->light, ICON_ABOVE);

    // Right: nav above domestic, 2 columns each
    y = top;
    const int row_h = (H - top - M - 2 * HH - SG - 2 * G) / 4;
    section(scr, NAV, right_x, y, right_w, 2, row_h, F->text, TEXT);
    section(scr, DOMESTIC, right_x, y, right_w, 2, row_h, F->text, TEXT);

    // Brightness overlay, above everything (including settings) but not touchable
    dimmer = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(dimmer);
    lv_obj_set_size(dimmer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(dimmer, lv_color_black(), 0);
    lv_obj_remove_flag(dimmer, LV_OBJ_FLAG_CLICKABLE);

    apply_palette();
    apply_brightness();
}

void ui_set_state(int circuit, bool on) {
    if (circuit < 0 || circuit >= NUM_CIRCUITS) return;
    state[circuit] = on;
    lv_obj_t *btn = btns[circuit];
    if (!btn) return;
    if (on) lv_obj_add_state(btn, LV_STATE_CHECKED);
    else    lv_obj_remove_state(btn, LV_STATE_CHECKED);
}
