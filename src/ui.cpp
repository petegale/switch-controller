#include "ui.h"
#include "panel_config.h"
#include "board.h"
#include "pages.h"
#include "history.h"
#include "waves.h"
#include "overlay.h"
#include <lvgl.h>
#include <lvgl_private.h>   // the touch's pressed object, to cancel it when a swipe starts
#include <string.h>
#include <time.h>

// Landscape switch panel: a header bar with the title and a settings gear, then the
// switches: the lights in one block, everything else in another, laid out
// automatically (see layout() below).
//
// Works on both screens: every size below is written for the 4.3B (800 x 480) and
// scaled from the actual screen height, so the 5B (1024 x 600) gets the same layout
// at 1.25x with bigger fonts.
//
// Brightness: neither board can dim its backlight, so brightness is done in software
// with a dark overlay over the whole screen.
// Night mode: dim red colours throughout.

LV_FONT_DECLARE(panel_font_bold_16);
LV_FONT_DECLARE(panel_font_bold_20);
LV_FONT_DECLARE(panel_font_bold_24);
LV_FONT_DECLARE(warn_icon_21);
LV_FONT_DECLARE(warn_icon_27);
LV_FONT_DECLARE(panel_font_bold_30);
LV_FONT_DECLARE(panel_font_24);
LV_IMAGE_DECLARE(bulb_icon_s);
LV_IMAGE_DECLARE(bulb_icon_l);
LV_FONT_DECLARE(panel_font_28);
LV_FONT_DECLARE(panel_font_30);
LV_FONT_DECLARE(panel_font_36);
LV_FONT_DECLARE(panel_font_44);

// Fonts for each screen size
struct Fonts {
    const lv_font_t *name;      // switch names, battery reading in the header
    const lv_font_t *name_s;    // switch names when there are too many to fit at the usual size
    const lv_image_dsc_t *bulb; // the bulb above a light's name
    const lv_font_t *light;     // detail card text
    const lv_font_t *text;      // settings text
    const lv_font_t *heading;   // smaller text on cards and pages
    const lv_font_t *big;       // icons on the alerts card, larger text on pages
    const lv_font_t *icon;      // the gear in the header: close to the height of its text
    const lv_font_t *warn;      // the alerts triangle beside it, a pixel smaller as it looks larger
    const lv_font_t *small;     // tags under a switch's name
};
static const Fonts FONTS_SMALL = {   // 800 x 480
    &panel_font_bold_24, &panel_font_bold_20, &bulb_icon_s, &panel_font_24, &panel_font_28, &lv_font_montserrat_20, &lv_font_montserrat_28, &lv_font_montserrat_22, &warn_icon_21,
    &panel_font_bold_16,
};
static const Fonts FONTS_LARGE = {   // 1024 x 600
    &panel_font_bold_30, &panel_font_bold_24, &bulb_icon_l, &panel_font_30, &panel_font_36, &lv_font_montserrat_24, &lv_font_montserrat_36, &lv_font_montserrat_28, &warn_icon_27,
    &panel_font_bold_20,
};
static const Fonts *F = &FONTS_SMALL;
static const lv_font_t *f_name;   // the size in use: F->name, or F->name_s if that's too big

// ---------- colours ----------

struct Palette {
    uint32_t bg, wave, card, off, line, off_text, on, on_text, accent, label, fault, fault_text, fault_border, warn, knob;
    uint8_t wave_strength;
    uint32_t on_line, slider, trough, rate, alarm_text, stripe;
    uint8_t stripe_strength;
};
// Light, the default: grey switches on white. On and Fault are tints with dark text, so each
// has a strong edge too: the tints alone are close to the grey, and to each other for
// someone with red-green colour blindness.
static const Palette LIGHT = {
    0xFFFFFF,   // background
    0x7F8A90,   // wave lines on it, faint (see wave_strength)
    0xFFFFFF,   // pop-up cards
    0xDEDFDE,   // switch off: a grey the 16-bit screen shows with no tint
    0x8C8E8C,   // thin outline round switches that are off, tiles and cards
    0x14181A,   // dark text, the same everywhere
    0x93DDA3,   // switch on and ticks: a green tint
    0x14181A,   // text on an on switch
    0xDD8516,   // battery bar and graphs: a deeper amber than on the dark screen
    0x545B5F,   // quieter text: captions on cards and pages
    0xF7B0AB,   // switch in fault: a red tint
    0x14181A,   // text on a fault
    0xC4302B,   // fault outline and red alerts
    0xA04E00,   // orange alerts
    0x3A4246,   // slider and toggle knobs
    60,
    0x1B7F38,   // edge of an on switch, and sliders: a deep green
    0xB5B6B5,   // slider and toggle tracks
    0xB5B6B5,   // the empty part of the battery bar
    0x0B6F8F,   // rate line on the charts: apart from the columns
    0xFFFFFF,   // text on the battery alarm
    0xC4302B,   // stripes over a fault
    56,         // and how much they show, 0-255
};
static const Palette DARK = {
    0x070F0E,   // background
    0x7FB5AD,   // wave lines on it, faint (see wave_strength)
    0x101C1A,   // pop-up cards: darker than their buttons, which are the "off" colour
    0x1E312F,   // switch off
    0x3B5956,   // thin outline round switches that are off, tiles and cards
    0xE6EEEB,   // light text: just off white, the same everywhere
    0x22903E,   // switch on, sliders and ticks: a deep green
    0x000000,   // text on an on switch
    0xFFB45C,   // battery bar and graphs: amber
    0x9DB1AD,   // quieter text: captions on cards and pages
    0xC4302B,   // switch in fault
    0xE6EEEB,   // text on a fault
    0xFF5C57,   // fault outline and red alerts
    0xFFB45C,   // orange alerts: the same amber
    0xE6EEEB,   // slider and toggle knobs
    33,
    0x22903E,   // no edge on an on switch: the same green
    0x1E312F,
    0x070F0E,
    0x6FD3C4,
    0x000000,
    0x000000,
    60,
};
// Night: all red, to keep night vision. On, Off and Fault differ in brightness and
// pattern too, not just shade, so they can be told apart at a glance and with red-green
// colour blindness (checked: On/Off 3.5:1; Fault has stripes and a bright outline).
static const Palette NIGHT = {
    0x000000,
    0xB03A30,   // waves
    0x0A0202,   // cards
    0x1A0606,   // off
    0x641A18,   // outline
    0xC84236,   // text on off
    0xC82A1E,   // on: clearly brighter than off
    0x000000,   // text on on
    0xC82A1E,
    0xA0332A,   // quieter text
    0x4A0B08,   // fault: darker than on, with bright stripes
    0xFF8A70,
    0xFF3020,
    0xE84A30,   // orange alerts: between a red alert and the text, in brightness
    0xE85A48,
    38,
    0xC82A1E,
    0x3A0E0C,   // slider and toggle tracks, and the empty part of the battery bar
    0x3A0E0C,
    0xFF8A70,
    0x000000,
    0xFF3020,
    70,
};

// ---------- spacing ----------
// Written in pixels for the 800 x 480 screen; px() scales them to the real screen.

static int W = 800, H = 480;   // actual screen size, set in ui_create()
static int px(int v) { return (v * H + 240) / 480; }

static int BAR_H;        // header                                  56
static int M;            // margin at the sides                     28
static int M_TOP;        // gap under the header                    14
static int M_BOT;        // margin at the bottom, with the page dots 40
static int G;            // gap between buttons and panels          21
static int PAD;          // least space either side of a name       9
static int ICON_GAP;     // between the bulb and the name           8

static void set_spacing() {
    BAR_H = px(56);
    M = px(28);
    M_TOP = px(14);
    M_BOT = px(40);
    G = px(21);
    PAD = px(9);
    ICON_GAP = px(8);
}

static const int MIN_BRIGHTNESS = 20;

// ---------- state ----------

static CircuitState st[MAX_CIRCUITS];
static lv_obj_t *btns[MAX_CIRCUITS];
static lv_obj_t *tags[MAX_CIRCUITS];   // FAULT and so on, under the name on each switch
static bool tag_big[MAX_CIRCUITS];     // room for the words (else just a mark)
static lv_obj_t *timer_tags[MAX_CIRCUITS];   // "OFF 08:02", same place, while it's on and will switch off after sunrise
static uint32_t timer_shown[MAX_CIRCUITS];    // the time each shows, 0 = hidden
static AlertInfo alerts[MAX_ALERTS];
static int n_alerts = 0;
static char alert_text[110];           // a new alert in words, or ""
static bool words_minor = false;       // it's an orange one
static lv_obj_t *alert_lbl = nullptr;  // shows it in the header bar
static lv_obj_t *alert_btn = nullptr;  // then the triangle and count, left of the gear
static lv_obj_t *alerts_card = nullptr;     // the list, when open
static lv_obj_t *clock_lbl = nullptr;  // the time, at the right-hand end
static char clock_text[8] = "--:--";
static lv_obj_t *gear_btn = nullptr;
static int bar_left;                   // where the title ends
static lv_obj_t *batt_lbl = nullptr;   // battery reading in the header bar, same place
static char batt_text[48];
static lv_obj_t *main_scr = nullptr;   // the switch panel's screen (charts have their own)
static lv_obj_t *tileview = nullptr;   // pages: switches, battery, tanks
static lv_obj_t *dots[3];              // page dots in the header bar
static const int N_PAGES = 3;
static lv_obj_t *detail_card = nullptr;     // press-and-hold detail card, when open
static int brightness = 100;
static ScreenMode mode = MODE_LIGHT;

static lv_obj_t *dimmer = nullptr;     // dark overlay for brightness
static lv_obj_t *settings = nullptr;   // settings panel (with backdrop), when open
static lv_obj_t *setup_panel = nullptr;      // setup panel, when open
static lv_obj_t *setup_body = nullptr;       // what's under its title: the codes, or "keep this open"
static lv_obj_t *confirm = nullptr;    // "Turn X on?" dialog, when open

// Shared styles, so a change of mode can recolour everything at once
static lv_style_t st_screen, st_bar, st_dot, st_edge, st_btn, st_btn_on, st_btn_fault, st_btn_offfault, st_tag_fault, st_tag_warn, st_label, st_card,
                  st_slider_main, st_slider_ind, st_knob;

// ---------- palette ----------

// Diagonal stripes over a fault: with the word FAULT, a cue that doesn't depend on seeing red.
static const int STRIPE = 16;   // tile size; the stripes repeat seamlessly across tiles
static uint8_t stripe_px[STRIPE * STRIPE * 4];
static lv_image_dsc_t stripes;

static void make_stripes(uint32_t colour, uint8_t a) {
    const uint8_t r = colour >> 16, g = colour >> 8, b = colour;
    for (int y = 0; y < STRIPE; y++) {
        for (int x = 0; x < STRIPE; x++) {
            uint8_t *p = &stripe_px[(y * STRIPE + x) * 4];   // B, G, R, A
            bool band = ((x + y) % STRIPE) < STRIPE / 2;
            p[0] = b; p[1] = g; p[2] = r;
            p[3] = band ? a : 0;
        }
    }
    memset(&stripes, 0, sizeof(stripes));
    stripes.header.magic = LV_IMAGE_HEADER_MAGIC;
    stripes.header.cf = LV_COLOR_FORMAT_ARGB8888;
    stripes.header.w = STRIPE;
    stripes.header.h = STRIPE;
    stripes.header.stride = STRIPE * 4;
    stripes.data_size = sizeof(stripe_px);
    stripes.data = stripe_px;
}

// Just inside the edge: LVGL doesn't round a tiled picture's corners, so they'd show outside the button's
static void draw_stripes(lv_event_t *e) {
    lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
    if (!lv_obj_has_state(btn, LV_STATE_USER_1)) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.bg_image_src = &stripes;
    d.bg_image_tiled = true;
    lv_area_t a;
    lv_obj_get_coords(btn, &a);
    lv_area_increase(&a, -px(3), -px(3));
    // The last tiles would run past the right and bottom, so clip them
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t was = layer->_clip_area, clip;
    if (!lv_area_intersect(&clip, &was, &a)) return;
    layer->_clip_area = clip;
    lv_draw_rect(layer, &d, &a);
    layer->_clip_area = was;
}

static void sync_bulb(lv_obj_t *btn);

static void apply_palette() {
    const bool night = mode == MODE_NIGHT;
    const Palette &p = night ? NIGHT : mode == MODE_DARK ? DARK : LIGHT;
    const bool edge = mode != MODE_DARK;   // round a fault: on the dark screen its solid red is enough
    const lv_image_dsc_t *waves = waves_draw(W, H, p.bg, p.wave, p.wave_strength);
    if (waves) lv_image_cache_drop(waves);
    lv_style_set_bg_image_src(&st_screen, waves);
    lv_style_set_bg_color(&st_screen, lv_color_hex(p.bg));
    lv_style_set_text_color(&st_bar, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_dot, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_edge, lv_color_hex(p.line));   // as dark as the outlines
    lv_style_set_bg_color(&st_btn, lv_color_hex(p.off));
    lv_style_set_border_color(&st_btn, lv_color_hex(p.line));
    lv_style_set_text_color(&st_btn, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_btn_on, lv_color_hex(p.on));
    lv_style_set_border_color(&st_btn_on, lv_color_hex(p.on_line));
    lv_style_set_outline_color(&st_btn_on, lv_color_hex(p.on_line));
    lv_style_set_outline_width(&st_btn_on, p.on_line != p.on ? px(2) : 0);
    lv_style_set_text_color(&st_btn_on, lv_color_hex(p.on_text));
    lv_style_set_bg_color(&st_btn_fault, lv_color_hex(p.fault));
    lv_style_set_text_color(&st_btn_fault, lv_color_hex(p.fault_text));
    lv_style_set_border_color(&st_btn_fault, lv_color_hex(edge ? p.fault_border : p.fault));
    lv_style_set_outline_color(&st_btn_fault, lv_color_hex(p.fault_border));
    make_stripes(p.stripe, p.stripe_strength);
    lv_image_cache_drop(&stripes);
    lv_style_set_outline_width(&st_btn_fault, edge ? px(3) : 0);
    lv_style_set_outline_color(&st_btn_offfault, lv_color_hex(p.fault_border));
    lv_style_set_text_color(&st_tag_fault, lv_color_hex(p.fault_border));
    lv_style_set_text_color(&st_tag_warn, lv_color_hex(p.warn));
    lv_style_set_text_color(&st_label, lv_color_hex(p.label));
    lv_style_set_bg_color(&st_card, lv_color_hex(p.card));
    lv_style_set_border_color(&st_card, lv_color_hex(p.line));
    lv_style_set_text_color(&st_card, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_slider_main, lv_color_hex(p.slider));
    lv_style_set_bg_color(&st_slider_ind, lv_color_hex(p.on_line));
    lv_style_set_bg_color(&st_knob, lv_color_hex(p.knob));
    pages_palette(night, p.bg, p.card, p.off, p.line, p.off_text, p.label, p.accent, p.fault_border,
                  p.alarm_text, p.trough, p.rate);
    lv_obj_report_style_change(NULL);
    for (lv_obj_t *b : btns) if (b) sync_bulb(b);
}

static void apply_brightness() {
    lv_obj_set_style_bg_opa(dimmer, (lv_opa_t)((100 - brightness) * 255 / 100), 0);
}

static void init_styles() {
    lv_style_init(&st_screen);

    lv_style_init(&st_bar);
    lv_style_set_radius(&st_bar, 0);
    lv_style_set_border_width(&st_bar, 0);
    lv_style_set_pad_all(&st_bar, 0);

    lv_style_init(&st_edge);
    lv_style_set_bg_opa(&st_edge, LV_OPA_COVER);
    lv_style_init(&st_dot);
    lv_style_set_bg_opa(&st_dot, LV_OPA_COVER);

    lv_style_init(&st_btn);
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_radius(&st_btn, px(8));
    lv_style_set_border_width(&st_btn, 1);
    lv_style_set_shadow_width(&st_btn, 0);

    // Outlines drawn just inside the edge, as a thicker border would move the name
    lv_style_init(&st_btn_on);
    lv_style_set_outline_pad(&st_btn_on, -px(2));
    lv_style_init(&st_btn_fault);
    lv_style_set_outline_pad(&st_btn_fault, -px(3));

    lv_style_init(&st_btn_offfault);   // off, but faulted last time it was on: red outline
    lv_style_set_outline_width(&st_btn_offfault, px(3));
    lv_style_set_outline_pad(&st_btn_offfault, -px(3));
    lv_style_init(&st_tag_warn);       // an orange alert
    lv_style_init(&st_tag_fault);      // FAULT tag on an off switch: red text

    lv_style_init(&st_label);

    lv_style_init(&st_card);
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_radius(&st_card, px(14));
    lv_style_set_border_width(&st_card, 1);
    lv_style_set_pad_all(&st_card, px(24));

    lv_style_init(&st_slider_main);
    lv_style_set_bg_opa(&st_slider_main, LV_OPA_COVER);
    lv_style_init(&st_slider_ind);
    lv_style_set_bg_opa(&st_slider_ind, LV_OPA_COVER);
    lv_style_init(&st_knob);
    lv_style_set_bg_opa(&st_knob, LV_OPA_COVER);
    lv_style_set_pad_all(&st_knob, px(10));   // bigger knob, easier to grab
}

// A full-screen dark backdrop on the top layer, with a card in the middle.
static lv_obj_t *make_card(lv_obj_t *backdrop, int width) {
    lv_obj_t *card = lv_obj_create(backdrop);
    lv_obj_remove_style_all(card);
    lv_obj_add_style(card, &st_card, 0);
    lv_obj_set_size(card, width, LV_SIZE_CONTENT);
    lv_obj_center(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, px(12), 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static bool swiping();

static lv_obj_t *make_backdrop() {
    overlay_begin(!swiping());   // finished by overlay_show, once the card is filled in
    lv_obj_t *b = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(b, OVERLAY_OPA, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    return b;
}

static lv_obj_t *card_button(lv_obj_t *parent, const char *text, int w, lv_event_cb_t cb, void *user) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, &st_btn, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_size(b, w, px(60));
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, F->text, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

static void set_hidden(lv_obj_t *o, bool hidden) {
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// The top of a card: its name, and an X to close it
static void card_header(lv_obj_t *card, const char *text, lv_event_cb_t close) {
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, F->text, 0);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_t *x = card_button(row, LV_SYMBOL_CLOSE, px(60), close, NULL);
    lv_obj_set_height(x, px(52));
    lv_obj_set_style_text_font(lv_obj_get_child(x, 0), F->heading, 0);
}

// ---------- confirm dialog ----------

static int confirm_idx = -1;
static bool confirm_on = false;

static void close_confirm() {
    if (confirm) { overlay_close(confirm); confirm = nullptr; }
}

static void open_confirm(int idx, bool on) {
    close_confirm();
    confirm_idx = idx;
    confirm_on = on;
    confirm = make_backdrop();
    lv_obj_add_event_cb(confirm, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) close_confirm();
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *card = make_card(confirm, px(520));
    char q[NAME_LEN + 24];
    snprintf(q, sizeof(q), "Turn %s %s?", cfg.c[idx].name, on ? "on" : "off");
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, q);
    lv_obj_set_style_text_font(l, F->text, 0);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    card_button(row, "Cancel", px(220), [](lv_event_t *) { close_confirm(); }, NULL);
    lv_obj_t *yes = card_button(row, on ? "Turn on" : "Turn off", px(220), [](lv_event_t *) {
        close_confirm();
        if (confirm_idx >= 0 && confirm_idx < cfg.n) on_switch(confirm_idx, confirm_on);
    }, NULL);
    lv_obj_add_style(yes, &st_btn_on, 0);
    overlay_show(confirm);
}

// ---------- switches ----------

static void open_detail(int idx);

// The bulb takes the colour and fading of the switch's text. LVGL doesn't pass an
// image's colour down from its button, so this is called whenever the state changes.
static void sync_bulb(lv_obj_t *btn) {
    lv_obj_t *img = lv_obj_get_child_by_type(btn, 0, &lv_image_class);
    if (!img) return;
    lv_obj_set_style_image_recolor(img, lv_obj_get_style_text_color(btn, 0), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_style_image_opa(img, lv_obj_get_style_text_opa(btn, 0), 0);
}

static void switch_event(lv_event_t *e) {
    lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (lv_obj_has_state(btn, LV_STATE_USER_3)) return;   // its unit or channel is missing: hold for details
    bool on = !lv_obj_has_state(btn, LV_STATE_CHECKED);
    if (cfg.c[idx].confirm) { open_confirm(idx, on); return; }
    on_switch(idx, on);   // shows the new state at once
}

// ---------- detail card (press and hold a switch) ----------

static void close_detail() {
    if (detail_card) { overlay_close(detail_card); detail_card = nullptr; }
}

// "Turn off 30 mins after sunrise": the whole row can be tapped
static void sun_row(lv_obj_t *card, int idx, const SunOff &v) {
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), px(60));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, px(14), 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *box = lv_obj_create(row);
    lv_obj_remove_style_all(box);
    lv_obj_add_style(box, &st_btn, 0);
    lv_obj_add_style(box, &st_btn_on, LV_STATE_CHECKED);
    lv_obj_set_style_radius(box, px(6), 0);
    lv_obj_set_size(box, px(36), px(36));
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_state(box, LV_STATE_CHECKED, v.ticked);
    lv_obj_t *tick = lv_label_create(box);
    lv_label_set_text(tick, LV_SYMBOL_OK);
    lv_obj_set_style_text_font(tick, F->heading, 0);
    lv_obj_center(tick);
    set_hidden(tick, !v.ticked);

    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, "Turn off 30 mins after sunrise");
    lv_obj_set_style_text_font(l, F->light, 0);

    lv_obj_add_event_cb(row, [](lv_event_t *e) {
        lv_obj_t *box = lv_obj_get_child((lv_obj_t *)lv_event_get_current_target(e), 0);
        bool on = !lv_obj_has_state(box, LV_STATE_CHECKED);
        lv_obj_set_state(box, LV_STATE_CHECKED, on);
        set_hidden(lv_obj_get_child(box, 0), !on);
        sun_off_set((int)(intptr_t)lv_event_get_user_data(e), on);
    }, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
}

static void open_detail(int idx) {
    if (idx < 0 || idx >= cfg.n) return;
    close_detail();
    detail_card = make_backdrop();
    lv_obj_add_event_cb(detail_card, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) close_detail();
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *card = make_card(detail_card, px(520));
    card_header(card, cfg.c[idx].name, [](lv_event_t *) { close_detail(); });

    CircuitDetail d;
    circuit_detail(idx, d);
    auto line = [&](const char *text, const lv_font_t *font) {
        lv_obj_t *l = lv_label_create(card);
        lv_label_set_text(l, text);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_set_width(l, LV_PCT(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        return l;
    };
    lv_obj_t *state = line(d.state, F->light);
    if (d.problem) lv_obj_add_style(state, &st_tag_fault, 0);
    if (d.text[0]) line(d.text, F->heading);
    if (d.problem) lv_obj_add_style(line(d.where, F->heading), &st_label, 0);

    // At most one button
    FaultReset reset = fault_reset_kind(idx);
    if (reset != FAULT_NONE) {
        card_button(card, reset == FAULT_SWITCH_OFF ? "Switch off" : "Reset fault", LV_PCT(100), [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_event_get_user_data(e);
            close_detail();
            fault_reset(idx);
        }, (void *)(intptr_t)idx);
    }

    SunOff v;
    if (sun_off_get(idx, v)) {
        sun_row(card, idx, v);
        if (!v.next) lv_obj_add_style(line("Needs the time and position from the chartplotter once.", F->heading), &st_label, 0);
    }
    overlay_show(detail_card);
}

// ---------- alerts card (tap the triangle in the header) ----------

static void close_alerts() {
    if (alerts_card) { overlay_close(alerts_card); alerts_card = nullptr; }
}

// Red or orange; once dismissed, the given style, or the colour of what it's on
static void alert_colour(lv_obj_t *o, bool seen, bool minor, lv_style_t *seen_style) {
    lv_obj_remove_style(o, &st_tag_fault, 0);
    lv_obj_remove_style(o, &st_tag_warn, 0);
    if (!seen)           lv_obj_add_style(o, minor ? &st_tag_warn : &st_tag_fault, 0);
    else if (seen_style) lv_obj_add_style(o, seen_style, 0);
}

static bool alerts_seen() {
    for (int i = 0; i < n_alerts; i++) if (!alerts[i].seen) return false;
    return true;
}

static void open_alerts() {
    if (!n_alerts) return;
    alerts_card = make_backdrop();
    lv_obj_add_event_cb(alerts_card, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) close_alerts();
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *card = make_card(alerts_card, px(600));
    card_header(card, "Alerts", [](lv_event_t *) { close_alerts(); });
    if (!alerts_seen()) {
        lv_obj_t *top = lv_obj_get_child(card, 0);
        lv_obj_set_style_pad_column(top, px(12), 0);
        lv_obj_t *b = card_button(top, "Dismiss all", px(180), [](lv_event_t *) { close_alerts(); on_alerts_dismissed(); }, NULL);
        lv_obj_set_height(b, px(52));
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), F->light, 0);
        lv_obj_move_to_index(b, 1);
    }

    lv_obj_t *list = lv_obj_create(card);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(list, H - px(130), 0);   // scrolls if there are ever too many
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, px(16), 0);
    for (int i = 0; i < n_alerts; i++) {
        lv_obj_t *row = lv_obj_create(list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, px(16), 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *mark = lv_label_create(row);
        lv_label_set_text(mark, LV_SYMBOL_WARNING);
        lv_obj_set_style_text_font(mark, F->big, 0);
        alert_colour(mark, alerts[i].seen, alerts[i].minor, &st_label);
        lv_obj_t *col = lv_obj_create(row);
        lv_obj_remove_style_all(col);
        lv_obj_set_height(col, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(col, 1);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(col, px(2), 0);
        lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
        auto line = [&](const char *text, const lv_font_t *font) {
            lv_obj_t *l = lv_label_create(col);
            lv_label_set_text(l, text);
            lv_obj_set_style_text_font(l, font, 0);
            lv_obj_set_width(l, LV_PCT(100));
            return l;
        };
        line(alerts[i].what, F->light);
        lv_obj_add_style(line(alerts[i].todo, F->heading), &st_label, 0);
    }
    overlay_show(alerts_card);
}

static void add_switch(lv_obj_t *scr, int idx, int x, int y, int w, int h, bool bulb) {
    const CircuitCfg &c = cfg.c[idx];
    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_remove_style_all(btn);
    lv_obj_add_style(btn, &st_btn, 0);
    lv_obj_add_style(btn, &st_btn_on, LV_STATE_CHECKED);
    lv_obj_add_style(btn, &st_btn_fault, LV_STATE_USER_1);
    lv_obj_add_event_cb(btn, draw_stripes, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_style(btn, &st_btn_offfault, LV_STATE_USER_2);
    lv_obj_add_style(btn, &st_btn_offfault, LV_STATE_USER_3);   // unit or channel missing: not LV_STATE_DISABLED, so press and hold still works
    static lv_color_filter_dsc_t darker;   // pressed: darker, not see-through
    lv_color_filter_dsc_init(&darker, [](const lv_color_filter_dsc_t *, lv_color_t c, lv_opa_t o) { return lv_color_darken(c, o); });
    lv_obj_set_style_color_filter_dsc(btn, &darker, LV_STATE_PRESSED);
    lv_obj_set_style_color_filter_opa(btn, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    // Not LV_OBJ_FLAG_CHECKABLE: a tap toggles in switch_event, so a press and hold
    // (the detail card) doesn't switch the circuit.

    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

    // In the middle: the name, with a light's bulb above it. Everything is placed by
    // hand, so a tag appearing under the name doesn't move them.
    const int name_h = lv_font_get_line_height(f_name), tag_h = lv_font_get_line_height(F->small);
    const int bulb_h = bulb ? (int)F->bulb->header.h + ICON_GAP : 0;
    int name_y = (h - bulb_h - name_h) / 2 + bulb_h;
    if (bulb) name_y = min(name_y, h - tag_h - name_h);   // always leave room for a tag under a light's name
    const int tag_y = min(name_y + name_h, h - px(2) - tag_h);   // under the name, tucked up a little if it's tight
    tag_big[idx] = tag_y >= name_y + name_h - px(2);
    if (bulb) {
        lv_obj_t *icon = lv_image_create(btn);
        lv_image_set_src(icon, F->bulb);
        lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, name_y - bulb_h - 1);   // 1: the border
        sync_bulb(btn);
    }
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, c.name);
    lv_obj_set_style_text_font(lbl, f_name, 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_size(lbl, w - 2 * PAD, name_h);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, name_y - 1);

    // Both tags are hidden until needed, and never show together. With no room under
    // the name they go in the top corner.
    auto add_tag = [&]() {
        lv_obj_t *t = lv_label_create(btn);
        lv_label_set_text(t, "");
        lv_obj_set_style_text_font(t, F->small, 0);
        if (tag_big[idx]) lv_obj_align(t, LV_ALIGN_TOP_MID, 0, tag_y - 1);
        else              lv_obj_align(t, LV_ALIGN_TOP_RIGHT, -px(6), px(3));
        lv_obj_add_flag(t, LV_OBJ_FLAG_HIDDEN);
        return t;
    };
    lv_obj_t *tag = add_tag();   // FAULT and so on
    timer_tags[idx] = add_tag();   // "OFF 08:02" while it's on and will switch off after sunrise
    timer_shown[idx] = 0;

    lv_obj_add_event_cb(btn, switch_event, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_add_event_cb(btn, [](lv_event_t *e) {
        open_detail((int)(intptr_t)lv_event_get_user_data(e));
    }, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)idx);
    btns[idx] = btn;
    tags[idx] = tag;
    st[idx] = CS_OFF;
}

// ---------- automatic layout ----------
//
// Always the same design: the lights on the left, everything else on the right, each in
// list order. Every number of button columns (1-4) in each is tried. They get half the
// width each if every name fits, or else each gets the width its names need and the
// spare goes to the lights. The winner is the layout whose smallest button is biggest,
// without cutting a name short, losing the lights' bulbs or making a button too short to
// tap; ties go to full rows and squarer buttons.

static const int MAX_BLOCKS = 2;

struct Block {
    int n;
    int items[MAX_CIRCUITS];
    int need;      // narrowest button that fits the longest name
    bool lights;
};

struct Layout {
    int ncol;
    int start[MAX_BLOCKS + 1];   // first block of each column, then k
    int cc[MAX_BLOCKS];          // button columns in each column
    int colw[MAX_BLOCKS], tw[MAX_BLOCKS], rowh[MAX_BLOCKS];
    int smallest;                // smallest button side (negative if something doesn't fit)
    int score;                   // smallest, then squareness
};

static int text_width(const char *s, const lv_font_t *f) {
    lv_point_t p;
    lv_text_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

// Shortest light button with room for its bulb
static int bulb_height() { return (int)F->bulb->header.h + ICON_GAP + lv_font_get_line_height(f_name) + px(8); }

static bool evaluate(const Block *bl, int k, Layout &L, int top) {
    const int availW = W - 2 * M - (L.ncol - 1) * G;
    const int colH = H - top - M_BOT;
    int minw[MAX_BLOCKS], total = 0;
    bool halves = true;
    for (int j = 0; j < L.ncol; j++) {
        int need = 0, maxn = 0;
        for (int b = L.start[j]; b < L.start[j + 1]; b++) {
            need = max(need, bl[b].need);
            maxn = max(maxn, bl[b].n);
        }
        if (L.cc[j] > maxn) return false;   // more button columns than buttons
        minw[j] = L.cc[j] * need + (L.cc[j] - 1) * G;
        total += minw[j];
        if (minw[j] > availW / L.ncol) halves = false;
    }
    for (int j = 0; j < L.ncol; j++) {
        if (halves)              L.colw[j] = j ? availW - L.colw[0] : availW / L.ncol;
        else if (total > availW) L.colw[j] = availW * minw[j] / total;   // too narrow: everything shrinks
        else                     L.colw[j] = minw[j] + (bl[L.start[j]].lights ? availW - total : 0);
    }

    int smallest = INT32_MAX, diff = 0, empty = 0;
    for (int j = 0; j < L.ncol; j++) {
        L.tw[j] = (L.colw[j] - (L.cc[j] - 1) * G) / L.cc[j];
        int R = 0;
        for (int b = L.start[j]; b < L.start[j + 1]; b++) R += (bl[b].n + L.cc[j] - 1) / L.cc[j];
        for (int b = L.start[j]; b < L.start[j + 1]; b++) empty += (L.cc[j] - bl[b].n % L.cc[j]) % L.cc[j];
        L.rowh[j] = (colH - (R - 1) * G) / R;
        for (int b = L.start[j]; b < L.start[j + 1]; b++) {
            int s = min(L.tw[j], L.rowh[j]);
            if (L.tw[j] < bl[b].need) s = L.tw[j] - bl[b].need - 10000;   // a name won't fit
            if (bl[b].lights && L.rowh[j] < bulb_height()) s -= 5000;      // no room for bulbs
            if (L.rowh[j] < px(36)) s -= 20000;                            // too short to tap: worse
            smallest = min(smallest, s);
            diff = max(diff, abs(L.tw[j] - L.rowh[j]));
        }
    }
    // Biggest smallest button first; between equals, full rows and square buttons
    L.smallest = smallest;
    L.score = smallest * 1000 - min(999, diff + empty * px(60));
    return true;
}

static void layout(lv_obj_t *scr, int top) {
    f_name = F->name;
    const int g = G;   // the usual gap, put back at the end
    int step = 0;   // 1: smaller names, 2: smaller gaps too
again:
    static Block bl[MAX_BLOCKS];
    int k = 0;
    for (int light = 1; light >= 0; light--) {
        Block &b = bl[k];
        b.n = 0;
        b.lights = light;
        for (int i = 0; i < cfg.n; i++) if (cfg.c[i].bulb == (bool)light) b.items[b.n++] = i;
        if (!b.n) continue;
        b.need = 0;
        for (int i = 0; i < b.n; i++) b.need = max(b.need, text_width(cfg.c[b.items[i]].name, f_name) + 2 * PAD + 1);
        k++;
    }

    if (k == 0) {
        lv_obj_t *hint = lv_label_create(scr);
        lv_label_set_text(hint, "No switches set up yet.\nTap " LV_SYMBOL_SETTINGS " then Set up from phone.");
        lv_obj_add_style(hint, &st_label, 0);
        lv_obj_set_style_text_font(hint, F->heading, 0);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(hint, LV_ALIGN_CENTER, 0, BAR_H / 2);
        return;
    }

    // Side by side, with the best number of button columns in each
    Layout best;
    best.score = INT32_MIN;
    int combos = k == 1 ? 4 : 16;
    for (int combo = 0; combo < combos; combo++) {
        Layout L;
        L.ncol = k;
        for (int j = 0; j <= k; j++) L.start[j] = j;
        L.cc[0] = combo % 4 + 1;
        L.cc[1] = combo / 4 + 1;
        if (evaluate(bl, k, L, top) && L.score > best.score) best = L;
    }

    // Names cut short, or thin buttons: try again with smaller names, then smaller gaps
    int thin = INT32_MAX;
    for (int j = 0; j < best.ncol; j++) thin = min(thin, best.rowh[j]);
    if (step < 2 && (best.smallest < 0 || thin < px(52))) {
        step++;
        f_name = F->name_s;
        if (step == 2) G = px(14);
        goto again;
    }

    const int bulb_h = bulb_height();
    // Buttons fill their column exactly, so every page ends on the same line: spare
    // pixels are shared out, and the gaps are all the same.
    const int colH = H - top - M_BOT;
    int x = M;
    for (int j = 0; j < best.ncol; j++) {
        int cc = best.cc[j], R = 0, row = 0;
        for (int b = best.start[j]; b < best.start[j + 1]; b++) R += (bl[b].n + cc - 1) / cc;
        auto edge = [](int k, int n, int size) { return k * (size + G) / n; };   // where the k-th of n starts
        for (int b = best.start[j]; b < best.start[j + 1]; b++) {
            const Block &bk = bl[b];
            bool bulb = bk.lights && best.rowh[j] >= bulb_h;
            for (int i = 0; i < bk.n; i++) {
                int r = row + i / cc, c = i % cc;
                int bx = edge(c, cc, best.colw[j]), by = edge(r, R, colH);
                add_switch(scr, bk.items[i], x + bx, top + by, edge(c + 1, cc, best.colw[j]) - bx - G,
                           edge(r + 1, R, colH) - by - G, bulb);
            }
            row += (bk.n + cc - 1) / cc;
        }
        x += best.colw[j] + G;
    }
    G = g;
}

// ---------- settings panel ----------

static void close_settings() {
    if (settings) { overlay_close(settings); settings = nullptr; }
}

static void brightness_event(lv_event_t *e) {
    lv_obj_t *slider = (lv_obj_t *)lv_event_get_target(e);
    brightness = lv_slider_get_value(slider);
    apply_brightness();
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) on_settings_changed(brightness, mode);
}

static lv_obj_t *mode_btns[3];

static void show_mode() {
    for (int i = 0; i < 3; i++) lv_obj_set_state(mode_btns[i], LV_STATE_CHECKED, i == mode);
}

static void mode_event(lv_event_t *e) {
    ScreenMode m = (ScreenMode)(intptr_t)lv_event_get_user_data(e);
    if (m == mode) return;
    mode = m;
    show_mode();
    apply_palette();
    on_settings_changed(brightness, mode);
}

static lv_obj_t *settings_row(lv_obj_t *card, const char *text) {
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), px(64));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *lbl = lv_label_create(row);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, F->text, 0);
    return row;
}

static const char SETUP_TEXT[] = "Set up from phone";   // the button, and the title of the card it opens
static void open_setup();

void ui_open_settings() {
    if (settings) return;

    // Backdrop over the whole screen; tap it to close
    settings = make_backdrop();
    lv_obj_add_event_cb(settings, [](lv_event_t *e) {
        // Backdrop taps close it; taps on the panel itself don't
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) close_settings();
    }, LV_EVENT_CLICKED, NULL);

    lv_obj_t *card = make_card(settings, px(560));
    card_header(card, "Settings", [](lv_event_t *) { close_settings(); });

    // Brightness
    lv_obj_t *row = settings_row(card, "Brightness");
    lv_obj_set_style_pad_right(row, px(18), 0);   // room for the slider knob at 100 %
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

    // Light, dark or night: one rounded control, with the one in use lit
    lv_obj_t *modes = lv_obj_create(card);
    lv_obj_remove_style_all(modes);
    lv_obj_add_style(modes, &st_btn, 0);
    lv_obj_set_style_radius(modes, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(modes, px(4), 0);
    lv_obj_set_size(modes, LV_PCT(100), px(60));
    lv_obj_set_flex_flow(modes, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(modes, LV_OBJ_FLAG_SCROLLABLE);
    static const char *MODES[] = { "Light", "Dark", "Night" };   // as in ScreenMode
    for (int i = 0; i < 3; i++) {
        lv_obj_t *m = mode_btns[i] = lv_button_create(modes);
        lv_obj_remove_style_all(m);
        lv_obj_add_style(m, &st_btn_on, LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(m, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_set_style_radius(m, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_text_opa(m, LV_OPA_60, LV_STATE_PRESSED);
        lv_obj_set_height(m, LV_PCT(100));
        lv_obj_set_flex_grow(m, 1);
        lv_obj_t *l = lv_label_create(m);
        lv_label_set_text(l, MODES[i]);
        lv_obj_set_style_text_font(l, F->text, 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(m, mode_event, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    show_mode();

    // Circuits, battery monitor, Wi-Fi, title and backup, all on the setup page
    lv_obj_t *b = card_button(card, SETUP_TEXT, LV_PCT(100), [](lv_event_t *) { close_settings(); open_setup(); }, NULL);
    lv_obj_set_style_margin_top(b, px(8), 0);
    overlay_show(settings);
}

// ---------- setup panel ----------
// Wi-Fi is on while this is open. Two QR codes: join the Wi-Fi, then open the page.
// Once a phone has the page, they give way to a reminder to keep the panel open.

void ui_close_setup() {
    if (!setup_panel) return;
    overlay_close(setup_panel);
    setup_panel = setup_body = nullptr;
    on_setup_close();
}

// Centred text: a clear first line, then quieter details
static void setup_text(lv_obj_t *box, const char *first, const char *details) {
    for (int k = 0; k < 2; k++) {
        lv_obj_t *l = lv_label_create(box);
        lv_label_set_text(l, k ? details : first);
        lv_obj_set_width(l, LV_PCT(100));   // long names wrap instead of being cut off
        lv_obj_set_style_text_font(l, k ? F->heading : F->light, 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        if (k) { lv_obj_add_style(l, &st_label, 0); lv_obj_set_style_text_line_space(l, px(4), 0); }
        else   lv_obj_set_style_margin_top(l, px(8), 0);
    }
}

static lv_obj_t *setup_box(lv_obj_t *parent, lv_flex_flow_t flow, int gap) {
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, flow);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, flow == LV_FLEX_FLOW_ROW ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(box, gap, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    return box;
}

static void qr_block(lv_obj_t *parent, const char *data, const char *step, const char *details) {
    lv_obj_t *box = setup_box(parent, LV_FLEX_FLOW_COLUMN, px(4));
    lv_obj_set_flex_grow(box, 1);
    lv_obj_t *qr = lv_qrcode_create(box);
    lv_qrcode_set_size(qr, px(150));
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_obj_set_style_border_color(qr, lv_color_white(), 0);   // quiet zone, so phones can read it
    lv_obj_set_style_border_width(qr, px(8), 0);
    lv_qrcode_update(qr, data, strlen(data));
    setup_text(box, step, details);
}

static bool setupCode = false;   // the QR code is showing
static void setup_show(bool codes) {
    setupCode = codes;
    lv_obj_t *card = lv_obj_get_child(setup_panel, 0);
    if (setup_body) {
        lv_obj_add_flag(setup_body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_delete_async(setup_body);   // not at once: this may be its own button's tap
    }
    if (!codes) {
        setup_body = setup_box(card, LV_FLEX_FLOW_COLUMN, px(4));
        setup_text(setup_body, "Keep this open until you've finished", "Closing it stops the setup page on your phone.");
        lv_obj_t *b = card_button(setup_body, setup_home_wifi() ? "Show QR code" : "Show QR codes", LV_PCT(100), [](lv_event_t *) { setup_show(true); }, NULL);
        lv_obj_set_style_margin_top(b, px(24), 0);
        return;
    }
    setup_body = setup_box(card, LV_FLEX_FLOW_ROW, px(24));
    static char wifi[128], text[192];
    if (setup_home_wifi()) {
        // Already on your Wi-Fi: one code, for the page
        snprintf(text, sizeof(text), "%s\nYour phone must be on\n%s", setup_url() + 7, setup_home_wifi());   // without the http://
        qr_block(setup_body, setup_url(), "Open the setup page", text);
    } else {
        snprintf(wifi, sizeof(wifi), "WIFI:T:WPA;S:%s;P:%s;;", setup_ssid(), setup_password());
        snprintf(text, sizeof(text), "%s\nPassword %s", setup_ssid(), setup_password());
        qr_block(setup_body, wifi, "1. Join the Wi-Fi", text);
        qr_block(setup_body, setup_url(), "2. Open the setup page", setup_url() + 7);
    }
}

void ui_setup_loaded() { if (setup_body && setupCode) setup_show(false); }   // once: not each time the phone reloads it

static void open_setup() {
    if (setup_panel) return;
    bool ok = on_setup_open();   // first: it settles which Wi-Fi the page is on
    setup_panel = make_backdrop();
    lv_obj_t *card = make_card(setup_panel, px(setup_home_wifi() ? 600 : 700));
    card_header(card, SETUP_TEXT, [](lv_event_t *) { ui_close_setup(); });
    if (ok) { setup_show(true); overlay_show(setup_panel); return; }
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, "Wi-Fi didn't start. Try again, or restart the screen.");
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, F->light, 0);
    overlay_show(setup_panel);
}

// ---------- the panel ----------

static void show_header_right();

static void set_dots(int page) {
    for (int i = 0; i < N_PAGES; i++) {
        if (!dots[i]) continue;
        lv_obj_t *d = lv_obj_get_child(dots[i], 0);
        lv_obj_set_style_bg_opa(d, i == page ? LV_OPA_COVER : LV_OPA_30, 0);
    }
}

static int current_page() {
    if (!tileview) return 0;
    lv_obj_t *t = lv_tileview_get_tile_active(tileview);
    for (int i = 0; i < N_PAGES; i++) if (t && lv_obj_get_index(t) == i) return i;
    return 0;
}

int ui_current_page() { return current_page(); }

// ---------- page swipe ----------
// Swiping draws the next page over the current one, from the side the finger comes
// from. Only the strip that has just been uncovered is drawn at each step: the rest is
// already on the glass. The page itself is swapped at once, without telling LVGL to
// redraw it, so there is nothing left to draw when the swipe ends.

static lv_obj_t *edge_line = nullptr;   // thin line at the edge of the page coming in
static int swipe_target = -1;        // page coming in; -1 when none
static int swipe_from = 0;           // page it covers
static int swipe_shown = 0;          // the one of the two that strips are drawn from
static bool from_right = true;       // which side it comes in from
static int32_t swipe_x = 0;          // how far it has to go: W to 0 from the right, -W to 0 from the left
static bool strip_pending = false;   // a strip is waiting to be drawn
static bool strip_mine = false;      // this redraw request is a strip
static bool drawing = false;         // LVGL is drawing now
static bool missed = false;          // something else changed during the swipe: redrawn at the end
static lv_area_t missed_area;
static bool turned = false;          // it has gone back on itself: see swipe_end

static bool swiping() { return swipe_target >= 0; }

// Changes made between these two aren't redrawn
static void quiet(bool on) { lv_display_enable_invalidation(NULL, !on); }

// Redraw requests. During a swipe the screen shows parts of two pages, so anything but
// a strip would show a patch of the wrong one: it waits until the swipe ends.
static void on_redraw_request(lv_event_t *e) {
    lv_area_t *a = (lv_area_t *)lv_event_get_param(e);
    if (drawing) return;   // not a request: LVGL asks the same question to size the slices it draws
    overlay_changed(a);
    if (!swiping() || strip_mine || a->y2 < BAR_H) return;
    if (missed) lv_area_join(&missed_area, &missed_area, a);
    else        missed_area = *a;
    missed = true;
    a->x1 = a->x2 = a->y1 = a->y2 = 0;   // can't be refused: one pixel instead
}

static void show_quietly(int page) {
    if (page == swipe_shown) return;
    if (page == swipe_from) turned = true;
    quiet(true);
    lv_tileview_set_tile_by_index(tileview, page, 0, LV_ANIM_OFF);
    lv_obj_update_layout(main_scr);
    quiet(false);
    swipe_shown = page;
}

static int32_t edge_at(int32_t x) { return from_right ? x : W + x; }

// Draw the strip between two positions of the edge, and the line at its new one
static void draw_strip(int32_t was, int32_t now) {
    const int32_t lw = px(2);
    quiet(true);
    lv_obj_set_x(edge_line, from_right ? now : now - lw);
    if (now > 0 && now < W) lv_obj_remove_flag(edge_line, LV_OBJ_FLAG_HIDDEN);
    else                    lv_obj_add_flag(edge_line, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(main_scr);
    quiet(false);
    lv_area_t a;
    lv_area_set(&a, LV_MAX(0, LV_MIN(was, now) - (from_right ? 0 : lw)), BAR_H,
                LV_MIN(W, LV_MAX(was, now) + (from_right ? lw : 0)) - 1, H - 1);
    strip_mine = true;
    lv_inv_area(NULL, &a);
    strip_mine = false;
    strip_pending = true;
}

static void swipe_x_cb(void *, int32_t x) {
    if (x == swipe_x) return;
    int page = LV_ABS(x) < LV_ABS(swipe_x) ? swipe_target : swipe_from;   // coming in, or going back
    if (page != swipe_shown && strip_pending) return;   // the last strip needs the other page: wait for it
    show_quietly(page);
    draw_strip(edge_at(swipe_x), edge_at(x));
    swipe_x = x;
}

static void swipe_begin(int page, bool right) {
    lv_refr_now(NULL);   // draw anything waiting while the old page is still the one shown
    swipe_from = swipe_shown = current_page();
    swipe_target = page;
    from_right = right;
    swipe_x = right ? W : -W;
    strip_pending = missed = turned = false;
}

static void swipe_end(bool done) {
    int32_t was = edge_at(swipe_x), end = edge_at(done ? 0 : (from_right ? W : -W));
    int page = done ? swipe_target : swipe_from;
    bool whole = page != swipe_shown && strip_pending;   // rare: a turn at the very end
    show_quietly(page);
    draw_strip(whole ? 0 : was, whole ? W : end);
    lv_obj_add_flag(edge_line, LV_OBJ_FLAG_HIDDEN);
    swipe_target = -1;
    // After turning back, part of the page on the glass may be out of date: a switch that
    // changed while the other page was the one shown. Draw it all once more.
    if (turned)      lv_obj_invalidate(main_scr);
    else if (missed) lv_inv_area(NULL, &missed_area);
    missed = false;
    set_dots(page);
}

static bool swipe_to_target;
static void swipe_landed(lv_anim_t *) { swipe_end(swipe_to_target); }

// Carry on from where it is, to cover the page or go back, quicker the less there is to go
static void swipe_finish(bool done) {
    swipe_to_target = done;
    int32_t x = done ? 0 : (from_right ? W : -W);
    int32_t dist = LV_ABS(x - swipe_x);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, edge_line);
    lv_anim_set_exec_cb(&a, swipe_x_cb);
    lv_anim_set_values(&a, swipe_x, x);
    lv_anim_set_duration(&a, LV_MAX(80, dist * 280 / W));
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, swipe_landed);
    lv_anim_start(&a);
}

void ui_go_page_now(int page) {
    if (swiping()) {
        lv_anim_delete(edge_line, swipe_x_cb);
        lv_obj_add_flag(edge_line, LV_OBJ_FLAG_HIDDEN);
        swipe_target = -1;
        missed = false;
    }
    lv_tileview_set_tile_by_index(tileview, page, 0, LV_ANIM_OFF);
    lv_obj_invalidate(main_scr);
    set_dots(page);
}

void ui_go_page(int page) {
    if (!tileview || page < 0 || page >= N_PAGES || swiping()) return;
    int cur = current_page();
    if (page == cur) return;
    if (lv_screen_active() != main_scr) { ui_go_page_now(page); return; }
    swipe_begin(page, page > cur);
    swipe_finish(true);
}

// Watches every touch. A drag that is mostly sideways becomes a page swipe: the
// press on whatever was under the finger is cancelled and the new page's edge follows it.
static bool swipe_hook(lv_indev_t *indev, bool down, int x, int y) {
    enum { IDLE, WATCHING, IGNORING, SWIPING };
    static int state = IDLE;
    static int x0, y0, lastx, lastx2;
    static uint32_t lastt, lastt2;

    if (!down) {
        bool was = state == SWIPING;
        state = IDLE;
        if (!was) return false;
        if (!swiping()) return true;
        // Let go: finish if it's most of the way, or was flicked that way
        int32_t sx = swipe_x;
        int32_t vel = (lastt != lastt2) ? (lastx - lastx2) * 1000 / (int32_t)(lastt - lastt2) : 0;   // px/s
        bool forward = from_right;
        bool done = forward ? (sx < W * 2 / 3 || vel < -W) : (sx > -W * 2 / 3 || vel > W);
        if (forward && vel > W / 2) done = false;
        if (!forward && vel < -W / 2) done = false;
        swipe_finish(done);
        return true;
    }

    if (state == IDLE) {
        // A fresh touch. Swipes only on the main pages with nothing open over them.
        bool ok = tileview && lv_screen_active() == main_scr && !swiping() &&
                  lv_obj_get_child_count(lv_layer_top()) == 0 && y > BAR_H;
        state = ok ? WATCHING : IGNORING;
        x0 = x; y0 = y;
        return false;
    }
    if (state == IGNORING) return false;

    if (state == WATCHING) {
        int dx = x - x0, dy = y - y0;
        if (LV_ABS(dy) > px(24) && LV_ABS(dy) > LV_ABS(dx)) { state = IGNORING; return false; }
        if (LV_ABS(dx) < px(16) || LV_ABS(dx) < 2 * LV_ABS(dy)) return false;
        // The pages go round: left from the last page comes back to the first
        int target = (current_page() + (dx < 0 ? 1 : -1) + N_PAGES) % N_PAGES;
        // Take the finger over: whatever was pressed is let go without a click
        lv_obj_t *pressed = indev->pointer.act_obj;
        if (pressed) lv_obj_send_event(pressed, LV_EVENT_PRESS_LOST, indev);
        lv_indev_reset(indev, NULL);
        swipe_begin(target, dx < 0);
        x0 = x;   // the new page's edge starts at the screen edge
        state = SWIPING;
        lastx = lastx2 = x;
        lastt = lastt2 = lv_tick_get();
    }

    // Swiping: the edge follows the finger
    if (!swiping()) { state = IGNORING; return false; }   // the screen was rebuilt
    bool forward = from_right;
    int32_t sx = (forward ? W : -W) + (x - x0);
    sx = forward ? LV_CLAMP(0, sx, W) : LV_CLAMP(-W, sx, 0);
    swipe_x_cb(NULL, sx);
    if (x != lastx) { lastx2 = lastx; lastt2 = lastt; lastx = x; lastt = lv_tick_get(); }
    return true;
}

// The time in the header: UK time, or dashes until it's known
static void show_clock() {
    char buf[sizeof(clock_text)] = "--:--";
    if (time_t t = hist_now()) {
        struct tm l;
        localtime_r(&t, &l);
        strftime(buf, sizeof(buf), "%H:%M", &l);
    }
    if (!strcmp(buf, clock_text)) return;
    strcpy(clock_text, buf);
    show_header_right();   // the figures differ in width
}

static void build() {
    lv_obj_t *scr = main_scr;
    if (edge_line) lv_anim_delete(edge_line, swipe_x_cb);
    swipe_target = -1;
    missed = false;
    lv_obj_clean(scr);
    memset(btns, 0, sizeof(btns));
    memset(tags, 0, sizeof(tags));
    memset(timer_tags, 0, sizeof(timer_tags));
    memset(dots, 0, sizeof(dots));

    // Pages, side by side: swipe between them. Each fills the screen, under the header bar.
    tileview = lv_tileview_create(scr);
    lv_obj_set_size(tileview, W, H);
    lv_obj_set_pos(tileview, 0, 0);
    lv_obj_set_style_bg_opa(tileview, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(tileview, LV_SCROLLBAR_MODE_OFF);
    // The theme fades the scrollbar after a move, even a hidden one, and that redraws the whole screen again
    lv_obj_remove_style(tileview, NULL, (lv_style_selector_t)LV_PART_SCROLLBAR | (lv_style_selector_t)LV_STATE_ANY);
    lv_obj_t *page_obj[N_PAGES];
    for (int i = 0; i < N_PAGES; i++) {
        page_obj[i] = lv_tileview_add_tile(tileview, i, 0, LV_DIR_HOR);
        lv_obj_remove_flag(page_obj[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    lv_obj_remove_flag(tileview, LV_OBJ_FLAG_SCROLLABLE);   // swipes are handled by swipe_hook

    // The line at the edge of a page coming in, over the pages
    edge_line = lv_obj_create(scr);
    lv_obj_remove_style_all(edge_line);
    lv_obj_add_style(edge_line, &st_edge, 0);
    lv_obj_set_size(edge_line, px(2), H - BAR_H);
    lv_obj_set_pos(edge_line, 0, BAR_H);
    lv_obj_remove_flag(edge_line, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(edge_line, LV_OBJ_FLAG_HIDDEN);

    // Header bar
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_add_style(bar, &st_bar, 0);
    lv_obj_set_size(bar, W, BAR_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    // Everything in the bar is one colour, apart from a new alert in red
    char name[sizeof(cfg.title)];
    strlcpy(name, cfg.title, sizeof(name));
    for (char *c = name; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, name);
    lv_obj_set_style_text_font(title, F->name, 0);
    int title_w = LV_MIN(text_width(name, F->name) + 1, px(300));
    lv_obj_set_width(title, title_w);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, M, px(4));

    bar_left = M + title_w + px(24);

    clock_lbl = lv_label_create(bar);
    lv_obj_set_style_text_font(clock_lbl, F->name, 0);
    lv_label_set_text(clock_lbl, clock_text);

    // Right of the title, left of the gear: a new alert in words, otherwise the battery
    // reading and, if anything's wrong, the alerts triangle. Tap either alert for the list.
    alert_lbl = lv_label_create(bar);
    lv_obj_set_style_text_font(alert_lbl, F->heading, 0);
    lv_obj_set_style_text_align(alert_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(alert_lbl, LV_LABEL_LONG_DOT);
    lv_obj_add_flag(alert_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(alert_lbl, px(12));
    lv_obj_add_event_cb(alert_lbl, [](lv_event_t *) { open_alerts(); }, LV_EVENT_CLICKED, NULL);

    alert_btn = lv_button_create(bar);
    lv_obj_remove_style_all(alert_btn);
    lv_obj_set_style_opa(alert_btn, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_t *mark = lv_label_create(alert_btn);
    lv_label_set_text(mark, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_font(mark, F->warn, 0);
    lv_obj_set_style_text_font(lv_label_create(alert_btn), F->name, 0);   // how many
    lv_obj_add_event_cb(alert_btn, [](lv_event_t *) { open_alerts(); }, LV_EVENT_CLICKED, NULL);

    batt_lbl = lv_label_create(bar);
    lv_obj_set_style_text_align(batt_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    // Tap the reading for the battery page
    lv_obj_add_flag(batt_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(batt_lbl, px(12));
    lv_obj_set_style_opa(batt_lbl, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_add_event_cb(batt_lbl, [](lv_event_t *) { ui_go_page(1); }, LV_EVENT_CLICKED, NULL);

    gear_btn = lv_button_create(bar);
    lv_obj_remove_style_all(gear_btn);
    lv_obj_set_style_opa(gear_btn, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_t *gl = lv_label_create(gear_btn);
    lv_label_set_text(gl, LV_SYMBOL_SETTINGS);
    lv_obj_set_style_text_font(gl, F->icon, 0);
    lv_obj_add_event_cb(gear_btn, [](lv_event_t *) { ui_open_settings(); }, LV_EVENT_CLICKED, NULL);
    show_header_right();

    // Page dots, small, in the margin at the bottom of the screen; each can be tapped
    for (int i = 0; i < N_PAGES; i++) {
        lv_obj_t *hit = lv_obj_create(scr);
        lv_obj_remove_style_all(hit);
        lv_obj_set_size(hit, px(36), M_BOT);
        lv_obj_align(hit, LV_ALIGN_BOTTOM_MID, (i - 1) * px(36), 0);
        lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(hit, [](lv_event_t *e) { ui_go_page((int)(intptr_t)lv_event_get_user_data(e)); },
                            LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *d = lv_obj_create(hit);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, px(8), px(8));
        lv_obj_align(d, LV_ALIGN_CENTER, 0, 0);   // halfway between the buttons and the edge
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_style(d, &st_dot, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        dots[i] = hit;
    }
    set_dots(0);

    layout(page_obj[0], BAR_H + M_TOP);
    pages_build(page_obj[1], page_obj[2], BAR_H + M_TOP, M, M_BOT, G);
}

// Call twice a second: live values on the pages, and back to the switches after
// two minutes untouched on another page or a chart.
// Show or hide the "OFF 08:02" tag on each switch
static void show_timers() {
    for (int i = 0; i < cfg.n; i++) {
        if (!btns[i] || !timer_tags[i]) continue;
        uint32_t at = st[i] == CS_ON ? sun_goes_off(i) : 0;
        if (at == timer_shown[i]) continue;
        timer_shown[i] = at;
        if (at) {
            time_t t = at;
            struct tm l;
            char buf[16];
            localtime_r(&t, &l);
            strftime(buf, sizeof(buf), "OFF %H:%M", &l);
            lv_label_set_text(timer_tags[i], buf);
        }
        set_hidden(timer_tags[i], !at);
    }
}

void ui_tick() {
    pages_refresh();
    show_timers();
    show_clock();
    if (lv_display_get_inactive_time(NULL) < 120000) return;
    if (chart_is_open()) chart_close();
    if (current_page() != 0) ui_go_page(0);
}

lv_obj_t *ui_main_screen() { return main_scr; }

void ui_create(int saved_brightness, ScreenMode saved_mode) {
    brightness = LV_CLAMP(MIN_BRIGHTNESS, saved_brightness, 100);
    mode = saved_mode;

    // Size everything for the screen we're on
    W = lv_display_get_horizontal_resolution(NULL);
    H = lv_display_get_vertical_resolution(NULL);
    F = (H >= 600) ? &FONTS_LARGE : &FONTS_SMALL;
    set_spacing();
    init_styles();

    lv_obj_t *scr = lv_screen_active();
    main_scr = scr;
    lv_display_add_event_cb(lv_display_get_default(), on_redraw_request, LV_EVENT_INVALIDATE_AREA, NULL);
    lv_display_add_event_cb(lv_display_get_default(), [](lv_event_t *) { drawing = strip_pending = false; }, LV_EVENT_REFR_READY, NULL);
    lv_display_add_event_cb(lv_display_get_default(), [](lv_event_t *) { drawing = true; }, LV_EVENT_RENDER_START, NULL);
    lv_obj_add_style(scr, &st_screen, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    pages_init(F->small, F->heading, F->text, F->big, &panel_font_36, &panel_font_44, W, H);

    build();
    board_set_touch_hook(swipe_hook);

    // Brightness overlay, above everything (including settings) but not touchable
    dimmer = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(dimmer);
    lv_obj_set_size(dimmer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(dimmer, lv_color_black(), 0);
    lv_obj_remove_flag(dimmer, LV_OBJ_FLAG_CLICKABLE);

    apply_palette();
    apply_brightness();
}

// The right of the header, laid out from its right-hand end: battery, alerts, gear, time.
// The gaps say what belongs together: widest beside the battery and the time, a little less
// between the two icons, and least between the triangle and its number.
static void show_header_right() {
    if (!alert_lbl || !batt_lbl || !gear_btn) return;
    const int GAP = px(24), ICONS = px(16), COUNT = px(8);
    bool words = alert_text[0];
    // An icon as a button the height of the bar: touch reaches half way to the next icon, and
    // right across the gap to the battery or the time
    auto place = [&](lv_obj_t *btn, int edge, int w, int before, int after) {
        lv_obj_set_size(btn, before + w + after, BAR_H);
        lv_obj_align(btn, LV_ALIGN_RIGHT_MID, after - edge, px(4));
        lv_obj_align(lv_obj_get_child(btn, 0), LV_ALIGN_LEFT_MID, before, 0);
    };

    lv_label_set_text(clock_lbl, clock_text);
    lv_obj_align(clock_lbl, LV_ALIGN_RIGHT_MID, -M, px(4));
    int edge = M + text_width(clock_text, F->name) + GAP;   // from the right of the screen
    int gear_w = text_width(LV_SYMBOL_SETTINGS, F->icon);
    place(gear_btn, edge, gear_w, ICONS / 2, GAP);
    edge += gear_w;

    lv_label_set_text(alert_lbl, alert_text);
    set_hidden(alert_lbl, !words);
    if (words) alert_colour(alert_lbl, false, words_minor, nullptr);
    lv_obj_set_width(alert_lbl, W - bar_left - edge - GAP);
    lv_obj_align(alert_lbl, LV_ALIGN_RIGHT_MID, -edge - GAP, px(4));

    set_hidden(alert_btn, words || !n_alerts);
    if (n_alerts && !words) {
        lv_obj_t *count = lv_obj_get_child(alert_btn, 1);
        char num[4] = "";
        int fresh = 0;   // dismissed ones aren't counted
        for (int i = 0; i < n_alerts; i++) fresh += !alerts[i].seen;
        if (fresh > 1) snprintf(num, sizeof(num), "%d", fresh);
        lv_label_set_text(count, num);
        int mark_w = text_width(LV_SYMBOL_WARNING, F->warn);
        int w = mark_w + (num[0] ? COUNT + text_width(num, F->name) : 0);
        place(alert_btn, edge + ICONS, w, GAP, ICONS / 2);
        lv_obj_align(count, LV_ALIGN_LEFT_MID, GAP + mark_w + COUNT, 0);
        edge += ICONS + w;
        // The most serious one not dismissed; if all are, the same as the rest of the bar
        bool minor = true;
        for (int i = 0; i < n_alerts; i++) if (!alerts[i].seen && !alerts[i].minor) minor = false;
        for (int i = 0; i < 2; i++) alert_colour(lv_obj_get_child(alert_btn, i), alerts_seen(), minor, nullptr);
    }
    edge += GAP;
    lv_obj_set_width(batt_lbl, W - edge - bar_left);
    lv_obj_align(batt_lbl, LV_ALIGN_RIGHT_MID, -edge, px(4));
    // Larger, unless there are too many figures to fit
    lv_obj_set_style_text_font(batt_lbl, text_width(batt_text, F->name) <= lv_obj_get_style_width(batt_lbl, 0) ? F->name : F->heading, 0);
    lv_label_set_text(batt_lbl, batt_text);
    set_hidden(batt_lbl, words);
    lv_obj_invalidate(lv_obj_get_parent(batt_lbl));   // the whole bar in one go: in pieces, a letter can lose its edge
}

void ui_set_alerts(const AlertInfo *a, int n, const char *words) {
    char text[sizeof(alert_text)] = "";
    if (words[0]) snprintf(text, sizeof(text), LV_SYMBOL_WARNING " %s", words);
    bool same = n == n_alerts;
    for (int i = 0; i < n; i++) if (!strcmp(a[i].what, words)) words_minor = a[i].minor;
    for (int i = 0; same && i < n; i++)
        same = a[i].seen == alerts[i].seen && !strcmp(a[i].what, alerts[i].what) && !strcmp(a[i].todo, alerts[i].todo);
    if (same && !strcmp(text, alert_text)) return;
    for (int i = 0; i < n; i++) alerts[i] = a[i];
    n_alerts = n;
    strlcpy(alert_text, text, sizeof(alert_text));
    show_header_right();
    if (same || !alerts_card) return;
    lv_obj_delete(alerts_card);   // open: show the new list, or close if all is well
    alerts_card = nullptr;
    open_alerts();
}

void ui_set_battery(const char *text) {
    if (!strcmp(text, batt_text)) return;
    strlcpy(batt_text, text, sizeof(batt_text));
    show_header_right();
}

void ui_rebuild() {
    close_confirm();
    close_detail();
    close_alerts();
    build();
}

void ui_set_state(int circuit, CircuitState s) {
    if (circuit < 0 || circuit >= cfg.n) return;
    lv_obj_t *btn = btns[circuit];
    // A tap flips the button at once, before the unit reports back, so compare the button
    // as drawn too: if the command was lost, the next refresh puts the button back.
    bool want_checked = (s == CS_ON || s == CS_FAULT || s == CS_BYPASS);
    if (!btn || (st[circuit] == s && lv_obj_has_state(btn, LV_STATE_CHECKED) == want_checked)) return;
    bool missing = (s == CS_NOSIGNAL || s == CS_DUPLICATE || s == CS_NOCHANNEL);
    bool wake = (s == CS_FAULT || missing);
    if (wake && st[circuit] != s) board_wake();   // a new problem: light the screen so it's seen
    st[circuit] = s;
    if (want_checked) lv_obj_add_state(btn, LV_STATE_CHECKED);
    else              lv_obj_remove_state(btn, LV_STATE_CHECKED);
    if (s == CS_FAULT) lv_obj_add_state(btn, LV_STATE_USER_1);
    else               lv_obj_remove_state(btn, LV_STATE_USER_1);
    if (s == CS_OFF_FAULT) lv_obj_add_state(btn, LV_STATE_USER_2);
    else                   lv_obj_remove_state(btn, LV_STATE_USER_2);
    if (missing) lv_obj_add_state(btn, LV_STATE_USER_3);
    else         lv_obj_remove_state(btn, LV_STATE_USER_3);
    sync_bulb(btn);

    // The button says what is wrong; press and hold says why. Small buttons get only a
    // mark: the colour or outline already says it. A missing unit has no words here, as one
    // alert in the header says it for all its buttons.
    lv_obj_t *tag = tags[circuit];
    bool big = tag_big[circuit];
    const char *text = nullptr;
    switch (s) {
        case CS_FAULT:
        case CS_OFF_FAULT: text = big ? "FAULT" : LV_SYMBOL_WARNING; break;
        case CS_BYPASS:    text = big ? "BYPASS" : "BYP"; break;
        case CS_NOCHANNEL: text = big ? "MISSING" : nullptr; break;
        default: break;
    }
    lv_obj_remove_style(tag, &st_tag_fault, 0);
    if (s == CS_OFF_FAULT) lv_obj_add_style(tag, &st_tag_fault, 0);
    if (text) {
        lv_label_set_text(tag, text);
        lv_obj_remove_flag(tag, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(tag, LV_OBJ_FLAG_HIDDEN);
    }
}
