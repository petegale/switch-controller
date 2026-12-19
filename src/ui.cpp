#include "ui.h"
#include "panel_config.h"
#include "board.h"
#include "pages.h"
#include <lvgl.h>
#include <lvgl_private.h>   // the touch's pressed object, to cancel it when a swipe starts
#include <string.h>
#include <ctype.h>
#include <time.h>

// Landscape switch panel: a header bar with the title and a settings gear, then
// up to 4 groups of switches. The groups are laid out automatically from the
// saved layout (see layout() below).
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
    const lv_font_t *light;     // names on tiles with a bulb above
    const lv_font_t *text;      // other switch names, settings text
    const lv_font_t *icon;      // the bulb on bulb tiles
    const lv_font_t *heading;   // group headings, title, "Settings", setup captions
    const lv_font_t *gear;      // settings gear in the header
    const lv_font_t *small;     // FAULT and NO SIGNAL tags
};
static const Fonts FONTS_SMALL = {   // 800 x 480
    &panel_font_24, &panel_font_28, &panel_font_36, &lv_font_montserrat_20, &lv_font_montserrat_28,
    &lv_font_montserrat_14,
};
static const Fonts FONTS_LARGE = {   // 1024 x 600
    &panel_font_30, &panel_font_36, &panel_font_44, &lv_font_montserrat_24, &lv_font_montserrat_36,
    &lv_font_montserrat_20,
};
static const Fonts *F = &FONTS_SMALL;

// ---------- colours ----------

struct Palette {
    uint32_t bg, bar, off, off_text, on, on_text, label, accent, fault, fault_text, fault_border, timer;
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
    0xA93226,   // switch in fault
    0xFFFFFF,   // text on a fault
    0xFF6B5A,   // fault outline
    0xF2A93B,   // a timer is set: amber outline and tag
};
// Night: all red, to keep night vision. On, Off and Fault differ in brightness and
// pattern too, not just shade, so they can be told apart at a glance and with red-green
// colour blindness (checked: On/Off 3:1; Fault has stripes and a bright outline).
static const Palette NIGHT = {
    0x000000,
    0x0A0202,
    0x140404,   // off
    0xB03A30,   // text on off
    0xB4231A,   // on: clearly brighter than off
    0x000000,   // text on on
    0x7A2020,
    0x8B1A1A,
    0x4A0B08,   // fault: darker than on, with bright stripes
    0xFF8A70,
    0xFF3020,
    0xE07040,   // timer: orange-red, plain (no stripes)
};

// ---------- spacing ----------
// Written in pixels for the 800 x 480 screen; px() scales them to the real screen.

static int W = 800, H = 480;   // actual screen size, set in ui_create()
static int px(int v) { return (v * H + 240) / 480; }

static int BAR_H;        // header bar                              44
static int M;            // margin round the edge                   20
static int M_TOP;        // gap under the header bar                12
static int G;            // gap between buttons                     14
static int SG;           // gap between groups in a column          18
static int SPLIT;        // gap between columns of groups           30
static int HH;           // group heading height                    26

static void set_spacing() {
    BAR_H = px(52);
    M = px(20);
    M_TOP = px(12);
    G = px(14);
    SG = px(18);
    SPLIT = px(30);
    HH = px(26);
}

static const int MIN_BRIGHTNESS = 20;
static const char *BULB = "💡";

// ---------- state ----------

static CircuitState st[MAX_CIRCUITS];
static lv_obj_t *btns[MAX_CIRCUITS];
static lv_obj_t *tags[MAX_CIRCUITS];   // FAULT / NO SIGNAL label on each switch
static bool tag_big[MAX_CIRCUITS];     // tag has a line under the name (else a small corner tag)
static lv_obj_t *timer_tags[MAX_CIRCUITS];   // "TIMER" in the corner while a sunset timer is set
static bool timer_shown[MAX_CIRCUITS];
static lv_obj_t *alert_lbl = nullptr;  // warning in the header bar
static char alert_text[96];
static lv_obj_t *batt_lbl = nullptr;   // battery reading in the header bar, same place
static char batt_text[48];
static lv_obj_t *main_scr = nullptr;   // the switch panel's screen (charts have their own)
static lv_obj_t *tileview = nullptr;   // pages: switches, battery, tanks
static lv_obj_t *dots[3];              // page dots in the header bar
static lv_obj_t *test_lbl = nullptr;   // "TEST DATA" beside the title
static bool test_shown = false;
static const int N_PAGES = 3;
static lv_obj_t *detail_card = nullptr;     // press-and-hold detail card, when open
static int brightness = 100;
static bool night = false;

static lv_obj_t *dimmer = nullptr;     // dark overlay for brightness
static lv_obj_t *settings = nullptr;   // settings panel (with backdrop), when open
static lv_obj_t *setup_panel = nullptr;      // circuit setup panel, when open
static lv_obj_t *units_lbl = nullptr;  // switch units list on the setup panel
static lv_timer_t *setup_timer = nullptr;
static lv_obj_t *confirm = nullptr;    // "Turn X on?" dialog, when open

// Shared styles, so night mode can recolour everything at once
static lv_style_t st_screen, st_bar, st_btn, st_btn_on, st_btn_timer, st_tag_timer, st_btn_fault, st_btn_offfault, st_tag_fault, st_btn_nosig, st_label, st_card,
                  st_slider_main, st_slider_ind, st_knob;

// ---------- palette ----------

// Diagonal hazard stripes over a fault: a cue that doesn't depend on seeing red.
static const int STRIPE = 16;   // tile size; the stripes repeat seamlessly across tiles
static uint8_t stripe_px[STRIPE * STRIPE * 4];
static lv_image_dsc_t stripes;

// Day: dark bands over the red. Night: bright red bands, as dark bands wouldn't show
// on the dark night fault colour.
static void make_stripes(bool night_mode) {
    uint8_t r = night_mode ? 0xFF : 0, g = night_mode ? 0x30 : 0, b = night_mode ? 0x20 : 0;
    uint8_t a = night_mode ? 70 : 110;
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

static void apply_palette() {
    const Palette &p = night ? NIGHT : DAY;
    make_stripes(night);
    lv_image_cache_drop(&stripes);
    lv_style_set_bg_color(&st_screen, lv_color_hex(p.bg));
    lv_style_set_bg_color(&st_bar, lv_color_hex(p.bar));
    lv_style_set_text_color(&st_bar, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_btn, lv_color_hex(p.off));
    lv_style_set_text_color(&st_btn, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_btn_on, lv_color_hex(p.on));
    lv_style_set_text_color(&st_btn_on, lv_color_hex(p.on_text));
    lv_style_set_bg_color(&st_btn_fault, lv_color_hex(p.fault));
    lv_style_set_text_color(&st_btn_fault, lv_color_hex(p.fault_text));
    lv_style_set_border_color(&st_btn_fault, lv_color_hex(p.fault_border));
    lv_style_set_border_color(&st_btn_offfault, lv_color_hex(p.fault_border));
    lv_style_set_border_color(&st_btn_timer, lv_color_hex(p.timer));
    lv_style_set_bg_color(&st_tag_timer, lv_color_hex(p.timer));
    lv_style_set_text_color(&st_tag_fault, lv_color_hex(p.fault_border));
    lv_style_set_text_color(&st_label, lv_color_hex(p.label));
    lv_style_set_bg_color(&st_card, lv_color_hex(p.bar));
    lv_style_set_border_color(&st_card, lv_color_hex(p.off));
    lv_style_set_text_color(&st_card, lv_color_hex(p.off_text));
    lv_style_set_bg_color(&st_slider_main, lv_color_hex(p.off));
    lv_style_set_bg_color(&st_slider_ind, lv_color_hex(p.accent));
    lv_style_set_bg_color(&st_knob, lv_color_hex(night ? 0xC03A30 : 0xE8EDF2));
    pages_palette(night, p.bg, p.off, p.off_text, p.label, p.on, p.fault_border);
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

    lv_style_init(&st_btn_timer);      // a sunset timer is set: thick outline
    lv_style_set_border_width(&st_btn_timer, px(4));
    lv_style_init(&st_tag_timer);      // and a "TIMER" tag in the corner
    lv_style_set_bg_opa(&st_tag_timer, LV_OPA_COVER);
    lv_style_set_text_color(&st_tag_timer, lv_color_black());
    lv_style_set_radius(&st_tag_timer, px(6));
    lv_style_set_pad_hor(&st_tag_timer, px(6));
    lv_style_set_pad_ver(&st_tag_timer, px(2));

    lv_style_init(&st_btn_fault);
    lv_style_set_border_width(&st_btn_fault, px(3));
    make_stripes(false);
    lv_style_set_bg_image_src(&st_btn_fault, &stripes);
    lv_style_set_bg_image_tiled(&st_btn_fault, true);

    lv_style_init(&st_btn_offfault);   // off, but faulted last time it was on: red outline
    lv_style_set_border_width(&st_btn_offfault, px(3));
    lv_style_init(&st_tag_fault);      // FAULT tag on an off switch: red text

    lv_style_init(&st_btn_nosig);   // greyed out
    lv_style_set_bg_opa(&st_btn_nosig, LV_OPA_40);
    lv_style_set_text_opa(&st_btn_nosig, LV_OPA_50);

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

static lv_obj_t *make_backdrop() {
    lv_obj_t *b = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_60, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    return b;
}

static lv_obj_t *card_title(lv_obj_t *card, const char *text) {
    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, text);
    lv_obj_add_style(title, &st_label, 0);
    lv_obj_set_style_text_font(title, F->heading, 0);
    lv_obj_set_style_text_letter_space(title, px(2), 0);
    return title;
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

// ---------- confirm dialog ----------

static int confirm_idx = -1;
static bool confirm_on = false;

static void close_confirm() {
    if (confirm) { lv_obj_delete_async(confirm); confirm = nullptr; }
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
}

// ---------- switches ----------

static void open_detail(int idx);

static void switch_event(lv_event_t *e) {
    lv_obj_t *btn = (lv_obj_t *)lv_event_get_target(e);
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (lv_obj_has_state(btn, LV_STATE_USER_3)) return;   // no signal or duplicate ID: hold for details
    bool on = !lv_obj_has_state(btn, LV_STATE_CHECKED);
    if (cfg.c[idx].confirm) { open_confirm(idx, on); return; }
    on_switch(idx, on);   // shows the new state at once
}

// ---------- detail card (press and hold a switch) ----------

static int sun_idx = -1;   // the circuit whose sunset timer the open card shows

static void close_detail() {
    sun_idx = -1;
    if (detail_card) { lv_obj_delete_async(detail_card); detail_card = nullptr; }
}

// The sunset timer section (circuits set up for it, e.g. the anchor light)
static SunTimerView sun_v;
static lv_obj_t *sun_on_btn, *sun_off_btn, *sun_on_lbl, *sun_off_lbl, *sun_set_lbl;

static void sun_show() {
    if (sun_idx < 0) return;
    SunTimerView fresh;
    if (sun_timer_get(sun_idx, fresh)) { sun_v.next_on = fresh.next_on; sun_v.next_off = fresh.next_off; }
    auto hm = [](uint32_t e, char *out) {
        if (!e) { strcpy(out, "--:--"); return; }
        time_t t = e; struct tm l; localtime_r(&t, &l); strftime(out, 8, "%H:%M", &l);
    };
    char t[8], buf[48];
    hm(sun_v.next_on, t);
    snprintf(buf, sizeof(buf), "On at %s", t);
    lv_label_set_text(lv_obj_get_child(sun_on_btn, 0), buf);
    snprintf(buf, sizeof(buf), "%d min before sunset", sun_v.before);
    lv_label_set_text(sun_on_lbl, buf);
    hm(sun_v.next_off, t);
    snprintf(buf, sizeof(buf), "Off at %s", t);
    lv_label_set_text(lv_obj_get_child(sun_off_btn, 0), buf);
    snprintf(buf, sizeof(buf), "%d min after sunrise", sun_v.after);
    lv_label_set_text(sun_off_lbl, buf);
    if (sun_v.use_on) lv_obj_add_state(sun_on_btn, LV_STATE_CHECKED); else lv_obj_remove_state(sun_on_btn, LV_STATE_CHECKED);
    if (sun_v.use_off) lv_obj_add_state(sun_off_btn, LV_STATE_CHECKED); else lv_obj_remove_state(sun_off_btn, LV_STATE_CHECKED);
    lv_label_set_text(sun_set_lbl, sun_v.armed ? "Cancel timer" : "Set timer");
}

static void sun_changed() {
    if (!sun_v.use_on && !sun_v.use_off) sun_v.armed = false;   // nothing left to do
    sun_timer_set(sun_idx, sun_v);
    sun_show();
}

// One line: [On at 15:32]  30 min before sunset  [-] [+]
static lv_obj_t *sun_row(lv_obj_t *card, bool on_row, lv_obj_t **lbl) {
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, px(12), 0);
    lv_obj_t *b = card_button(row, "", px(210), [](lv_event_t *e) {
        bool on_row = lv_event_get_user_data(e) != nullptr;
        if (on_row) sun_v.use_on = !sun_v.use_on; else sun_v.use_off = !sun_v.use_off;
        sun_changed();
    }, on_row ? (void *)1 : nullptr);
    lv_obj_add_style(b, &st_btn_on, LV_STATE_CHECKED);
    lv_obj_set_height(b, px(52));
    *lbl = lv_label_create(row);
    lv_obj_set_style_text_font(*lbl, F->light, 0);
    lv_obj_set_flex_grow(*lbl, 1);
    static const char *SIGN[] = { "-", "+" };
    for (int k = 0; k < 2; k++) {
        lv_obj_t *pm = card_button(row, SIGN[k], px(60), [](lv_event_t *e) {
            intptr_t u = (intptr_t)lv_event_get_user_data(e);
            int step = (u & 1) ? 10 : -10;
            int &m = (u & 2) ? sun_v.before : sun_v.after;
            m = m + step < 0 ? 0 : m + step > 120 ? 120 : m + step;
            sun_changed();
        }, (void *)(intptr_t)(k | (on_row ? 2 : 0)));
        lv_obj_set_height(pm, px(52));
    }
    return b;
}

static void open_detail(int idx) {
    if (idx < 0 || idx >= cfg.n) return;
    close_detail();
    sun_idx = -1;
    bool has_sun = sun_timer_get(idx, sun_v);
    detail_card = make_backdrop();
    lv_obj_add_event_cb(detail_card, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) close_detail();
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *card = make_card(detail_card, px(has_sun ? 720 : 600));
    // Scrolls if it's ever taller than the screen
    lv_obj_set_style_max_height(card, H - px(16), 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    card_title(card, cfg.c[idx].name);
    static char text[512];
    circuit_detail(idx, text, sizeof(text));
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, F->light, 0);
    lv_obj_set_style_text_line_space(l, px(4), 0);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);

    if (has_sun) {
        lv_obj_t *h = card_title(card, "TIMER");
        lv_obj_set_style_margin_top(h, px(6), 0);
        if (!sun_v.ready) {
            lv_obj_t *n = lv_label_create(card);
            lv_label_set_text(n, "Needs the time and the boat's position from the chartplotter once. "
                                 "Both are kept after that, with the instruments off.");
            lv_obj_set_style_text_font(n, F->light, 0);
            lv_obj_set_width(n, LV_PCT(100));
            lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
        } else {
            sun_idx = idx;
            sun_on_btn = sun_row(card, true, &sun_on_lbl);
            sun_off_btn = sun_row(card, false, &sun_off_lbl);
        }
    }

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, sun_idx >= 0 ? LV_FLEX_ALIGN_SPACE_BETWEEN : LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (sun_idx >= 0) {
        lv_obj_t *set = card_button(row, "", px(260), [](lv_event_t *) {
            sun_v.armed = !sun_v.armed;
            if (sun_v.armed && !sun_v.use_on && !sun_v.use_off) sun_v.use_on = sun_v.use_off = true;
            sun_changed();
        }, NULL);
        sun_set_lbl = lv_obj_get_child(set, 0);
        sun_show();
    }
    card_button(row, "Close", px(220), [](lv_event_t *) { close_detail(); }, NULL);
}

static void add_switch(lv_obj_t *scr, int idx, int x, int y, int w, int h, bool icon_above) {
    const CircuitCfg &c = cfg.c[idx];
    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_remove_style_all(btn);
    lv_obj_add_style(btn, &st_btn, 0);
    lv_obj_add_style(btn, &st_btn_on, LV_STATE_CHECKED);
    lv_obj_add_style(btn, &st_btn_timer, LV_STATE_USER_4);   // before the fault styles, so their outline wins
    lv_obj_add_style(btn, &st_btn_fault, LV_STATE_USER_1);
    lv_obj_add_style(btn, &st_btn_offfault, LV_STATE_USER_2);
    lv_obj_add_style(btn, &st_btn_nosig, LV_STATE_USER_3);   // no signal / duplicate: not LV_STATE_DISABLED, so press and hold still works
    lv_obj_set_style_bg_opa(btn, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    // Not LV_OBJ_FLAG_CHECKABLE: a tap toggles in switch_event, so a press and hold
    // (the detail card) doesn't switch the circuit.

    const lv_font_t *font = icon_above ? F->light : F->text;
    if (icon_above && c.bulb) {
        // Bulb on top, name underneath
        lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(btn, px(6), 0);
        lv_obj_t *icon = lv_label_create(btn);
        lv_label_set_text(icon, BULB);
        lv_obj_set_style_text_font(icon, F->icon, 0);
    } else {
        lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
    char text[NAME_LEN + 8];
    snprintf(text, sizeof(text), "%s%s", (c.bulb && !icon_above) ? "💡 " : "", c.name);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(lbl, w - px(12));
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);

    // FAULT / NO SIGNAL tag, hidden until needed. Under the name if the button is tall
    // enough for another line, otherwise small in the top corner.
    lv_obj_t *tag = lv_label_create(btn);
    const lv_font_t *tag_font = F->heading;
    int need = 2 * px(4) + lv_font_get_line_height(font) + px(4) + lv_font_get_line_height(tag_font);
    if (icon_above && c.bulb) need += lv_font_get_line_height(F->icon) + px(6);
    tag_big[idx] = h >= need;
    if (tag_big[idx]) {
        lv_obj_set_style_text_font(tag, tag_font, 0);
        lv_obj_set_style_margin_top(tag, px(4), 0);
    } else {
        lv_obj_add_flag(tag, LV_OBJ_FLAG_FLOATING);
        lv_obj_set_style_text_font(tag, F->small, 0);
        lv_obj_align(tag, LV_ALIGN_TOP_RIGHT, -px(4), px(2));
    }
    lv_obj_add_flag(tag, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

    // "TIMER" in the top left corner while a sunset timer is set
    lv_obj_t *tt = lv_label_create(btn);
    lv_obj_add_style(tt, &st_tag_timer, 0);
    lv_obj_add_flag(tt, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_style_text_font(tt, F->small, 0);
    lv_label_set_text(tt, LV_SYMBOL_LOOP " TIMER");
    lv_obj_align(tt, LV_ALIGN_TOP_LEFT, px(4), px(4));
    lv_obj_add_flag(tt, LV_OBJ_FLAG_HIDDEN);
    timer_tags[idx] = tt;
    timer_shown[idx] = false;

    lv_obj_add_event_cb(btn, switch_event, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_add_event_cb(btn, [](lv_event_t *e) {
        open_detail((int)(intptr_t)lv_event_get_user_data(e));
    }, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)idx);
    btns[idx] = btn;
    tags[idx] = tag;
    st[idx] = CS_OFF;
}

static void add_heading(lv_obj_t *scr, const char *name, int x, int y, int w) {
    char up[NAME_LEN];
    int i = 0;
    for (; name[i] && i < NAME_LEN - 1; i++) up[i] = toupper((unsigned char)name[i]);
    up[i] = 0;
    lv_obj_t *lbl = lv_label_create(scr);
    lv_label_set_text(lbl, up);
    lv_obj_add_style(lbl, &st_label, 0);
    lv_obj_set_style_text_font(lbl, F->heading, 0);
    lv_obj_set_style_text_letter_space(lbl, px(2), 0);
    lv_obj_set_width(lbl, w);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(lbl, x + px(2), y);
}

// ---------- automatic layout ----------
//
// The groups keep their order and are placed in columns, left to right; a column
// can hold several groups one above the other. Every way of splitting the groups
// into columns, and every number of button columns (1-4) within each, is tried.
// Each column gets the width its names need, and spare width goes to bulb tiles.
// The winner is the layout whose smallest button is biggest, without cutting any
// name short or making a button too short to tap; ties go to squarer buttons.
// A layout with fewer columns wins if its buttons are at least 90 % as big. Groups with a bulb on every circuit get bulb-above tiles if tall enough.

struct GroupBox {
    int g, n;
    int items[MAX_CIRCUITS];
    int need;      // narrowest button that fits the longest name
    bool icons;    // every circuit has a bulb
};

struct Layout {
    int ncol;
    int start[MAX_GROUPS + 1];   // first group of each column, then k
    int cc[MAX_GROUPS];          // button columns in each column
    int colw[MAX_GROUPS], tw[MAX_GROUPS], rowh[MAX_GROUPS];
    int smallest;                // smallest button side (negative if something doesn't fit)
    int score;                   // smallest, then squareness
};

static const int ICON_MIN_H = 88;   // tall enough for a bulb above the name (scaled)
static const int MAX_ROW_H = 170;   // buttons no taller than this (scaled)

static int text_width(const char *s, const lv_font_t *f) {
    lv_point_t p;
    lv_text_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

static bool evaluate(const GroupBox *gb, int k, Layout &L, int top) {
    const int availW = W - 2 * M - (L.ncol - 1) * SPLIT;
    const int colH = H - top - M;
    // Each column first gets the width its names need; any width left over goes to
    // the columns of bulb tiles (or to all, if there are none).
    int minw[MAX_GROUPS], extraw[MAX_GROUPS], total = 0, extra_sum = 0;
    for (int j = 0; j < L.ncol; j++) {
        int need = 0, maxn = 0;
        bool icons = false;
        for (int g = L.start[j]; g < L.start[j + 1]; g++) {
            need = max(need, gb[g].need);
            maxn = max(maxn, gb[g].n);
            icons |= gb[g].icons;
        }
        if (L.cc[j] > maxn) return false;   // more button columns than buttons
        minw[j] = L.cc[j] * need + (L.cc[j] - 1) * G;
        total += minw[j];
        extraw[j] = icons ? L.cc[j] : 0;
        extra_sum += extraw[j];
    }
    if (!extra_sum) for (int j = 0; j < L.ncol; j++) { extraw[j] = minw[j]; extra_sum += minw[j]; }
    for (int j = 0; j < L.ncol; j++) {
        if (total <= availW) L.colw[j] = minw[j] + (availW - total) * extraw[j] / extra_sum;
        else                 L.colw[j] = availW * minw[j] / total;   // too narrow: everything shrinks
    }

    int smallest = INT32_MAX, diff = 0;
    for (int j = 0; j < L.ncol; j++) {
        L.tw[j] = (L.colw[j] - (L.cc[j] - 1) * G) / L.cc[j];
        int ng = L.start[j + 1] - L.start[j], R = 0;
        for (int g = L.start[j]; g < L.start[j + 1]; g++) R += (gb[g].n + L.cc[j] - 1) / L.cc[j];
        int rowh = (colH - ng * HH - (ng - 1) * SG - (R - ng) * G) / R;
        L.rowh[j] = min(rowh, px(MAX_ROW_H));
        for (int g = L.start[j]; g < L.start[j + 1]; g++) {
            int s = min(L.tw[j], L.rowh[j]);
            if (L.tw[j] < gb[g].need) s = L.tw[j] - gb[g].need - 10000;   // a name won't fit
            if (L.rowh[j] < px(36)) s -= 20000;                            // too short to tap: worse
            smallest = min(smallest, s);
            diff = max(diff, abs(L.tw[j] - L.rowh[j]));
        }
    }
    // Biggest smallest button first; between equals, the squarest buttons
    L.smallest = smallest;
    L.score = smallest * 1000 - min(999, diff);
    return true;
}

static void layout(lv_obj_t *scr, int top) {
    static GroupBox gb[MAX_GROUPS];
    int k = 0;
    for (int g = 0; g < cfg.n_groups; g++) {
        GroupBox &b = gb[k];
        b.g = g;
        b.n = 0;
        b.icons = true;
        for (int i = 0; i < cfg.n; i++) {
            if (cfg.c[i].group != g) continue;
            b.items[b.n++] = i;
            if (!cfg.c[i].bulb) b.icons = false;
        }
        if (!b.n) continue;   // empty groups aren't shown
        b.need = 0;
        for (int i = 0; i < b.n; i++) {
            const CircuitCfg &c = cfg.c[b.items[i]];
            char text[NAME_LEN + 8];
            snprintf(text, sizeof(text), "%s%s", (c.bulb && !b.icons) ? "💡 " : "", c.name);
            b.need = max(b.need, text_width(text, b.icons ? F->light : F->text) + px(12));
        }
        k++;
    }

    if (k == 0) {
        lv_obj_t *hint = lv_label_create(scr);
        lv_label_set_text(hint, "No circuits set up yet.\nTap " LV_SYMBOL_SETTINGS " then Set up circuits.");
        lv_obj_add_style(hint, &st_label, 0);
        lv_obj_set_style_text_font(hint, F->heading, 0);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(hint, LV_ALIGN_CENTER, 0, BAR_H / 2);
        return;
    }

    // The best layout for each number of columns
    static Layout bycols[MAX_GROUPS + 1];
    for (int n = 0; n <= MAX_GROUPS; n++) bycols[n].score = INT32_MIN;
    for (int mask = 0; mask < (1 << (k - 1)); mask++) {
        {
            Layout L;
            L.ncol = 0;
            L.start[L.ncol++] = 0;
            for (int b = 0; b < k - 1; b++) if (mask & (1 << b)) L.start[L.ncol++] = b + 1;
            L.start[L.ncol] = k;
            int combos = 1;
            for (int j = 0; j < L.ncol; j++) combos *= 4;
            for (int combo = 0; combo < combos; combo++) {
                int t = combo;
                for (int j = 0; j < L.ncol; j++) { L.cc[j] = t % 4 + 1; t /= 4; }
                if (evaluate(gb, k, L, top) && L.score > bycols[L.ncol].score) bycols[L.ncol] = L;
            }
        }
    }
    // Fewer columns win if their buttons are nearly as big (90 %): it keeps related
    // groups together, as in the original layout (nav above domestic).
    int top_small = INT32_MIN, top_n = 1;
    for (int n = 1; n <= k; n++) {
        if (bycols[n].score == INT32_MIN) continue;
        if (bycols[n].smallest > top_small) top_small = bycols[n].smallest;
        if (bycols[n].score > bycols[top_n].score || bycols[top_n].score == INT32_MIN) top_n = n;
    }
    Layout best = bycols[top_n];   // nothing fits well: the best there is
    if (top_small > 0) {
        for (int n = 1; n <= k; n++) {
            if (bycols[n].score != INT32_MIN && bycols[n].smallest * 100 >= top_small * 90) { best = bycols[n]; break; }
        }
    }

    int x = M;
    for (int j = 0; j < best.ncol; j++) {
        int y = top;
        for (int g = best.start[j]; g < best.start[j + 1]; g++) {
            const GroupBox &b = gb[g];
            add_heading(scr, cfg.groups[b.g], x, y, best.colw[j]);
            y += HH;
            bool icon_above = b.icons && best.rowh[j] >= px(ICON_MIN_H);
            int cc = best.cc[j];
            for (int i = 0; i < b.n; i++) {
                int r = i / cc, c = i % cc;
                add_switch(scr, b.items[i], x + c * (best.tw[j] + G), y + r * (best.rowh[j] + G),
                           best.tw[j], best.rowh[j], icon_above);
            }
            int rows = (b.n + cc - 1) / cc;
            y += rows * best.rowh[j] + (rows - 1) * G + SG;
        }
        x += best.colw[j] + SPLIT;
    }
}

// ---------- settings panel ----------

static void close_settings() {
    if (settings) { lv_obj_delete_async(settings); settings = nullptr; }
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
    card_title(card, "Settings");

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

    // Set up circuits: the whole row is the button
    row = settings_row(card, "Set up circuits");
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_t *arrow = lv_label_create(row);
    lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(arrow, F->heading, 0);
    lv_obj_add_event_cb(row, [](lv_event_t *) { close_settings(); open_setup(); }, LV_EVENT_CLICKED, NULL);

    // Done
    lv_obj_t *done = card_button(card, "Done", LV_PCT(100), [](lv_event_t *) { close_settings(); }, NULL);
    (void)done;
}

// ---------- circuit setup panel ----------
// Wi-Fi is on while this is open. Two QR codes: join the Wi-Fi, then open the page.

static void refresh_units(lv_timer_t *) {
    if (!units_lbl) return;
    static char buf[256];
    units_summary(buf, sizeof(buf));
    lv_label_set_text(units_lbl, buf);
}

void ui_close_setup() {
    if (!setup_panel) return;
    if (setup_timer) { lv_timer_delete(setup_timer); setup_timer = nullptr; }
    lv_obj_delete_async(setup_panel);
    setup_panel = nullptr;
    units_lbl = nullptr;
    on_setup_close();
}

static lv_obj_t *qr_block(lv_obj_t *parent, const char *data, const char *caption) {
    lv_obj_t *col = lv_obj_create(parent);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, px(330), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, px(8), 0);

    lv_obj_t *qr = lv_qrcode_create(col);
    lv_qrcode_set_size(qr, px(150));
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_obj_set_style_border_color(qr, lv_color_white(), 0);   // quiet zone, so phones can read it
    lv_obj_set_style_border_width(qr, px(8), 0);
    lv_qrcode_update(qr, data, strlen(data));

    lv_obj_t *l = lv_label_create(col);
    lv_label_set_text(l, caption);
    lv_obj_set_style_text_font(l, F->heading, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return col;
}

static void open_setup() {
    if (setup_panel) return;
    setup_panel = make_backdrop();
    lv_obj_t *card = make_card(setup_panel, px(740));
    lv_obj_set_style_pad_all(card, px(16), 0);
    lv_obj_set_style_pad_row(card, px(8), 0);
    card_title(card, "Set up circuits");

    if (!on_setup_open()) {
        lv_obj_t *l = lv_label_create(card);
        lv_label_set_text(l, "Wi-Fi didn't start. Try again, or restart the screen.");
        lv_obj_set_style_text_font(l, F->heading, 0);
    } else {
        lv_obj_t *row = lv_obj_create(card);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

        static char wifi[96], cap1[96], cap2[96];
        if (setup_home_wifi()) {
            // Already on your Wi-Fi: one code, for the page
            snprintf(cap2, sizeof(cap2), "Open the setup page\n%s\nYour phone must be on %s", setup_url(), setup_home_wifi());
            qr_block(row, setup_url(), cap2);
        } else {
        snprintf(wifi, sizeof(wifi), "WIFI:T:WPA;S:%s;P:%s;;", setup_ssid(), setup_password());
        snprintf(cap1, sizeof(cap1), "1. Join the Wi-Fi\n%s\nPassword %s", setup_ssid(), setup_password());
        snprintf(cap2, sizeof(cap2), "2. Open the setup page\n%s", setup_url());
        qr_block(row, wifi, cap1);
        qr_block(row, setup_url(), cap2);
        }

        units_lbl = lv_label_create(card);
        lv_obj_add_style(units_lbl, &st_label, 0);
        lv_obj_set_style_text_font(units_lbl, F->heading, 0);
        refresh_units(nullptr);
        setup_timer = lv_timer_create(refresh_units, 1000, NULL);
    }

    card_button(card, "Done", LV_PCT(100), [](lv_event_t *) { ui_close_setup(); }, NULL);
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
// Swiping pulls a skeleton of the next page (its boxes, no text) over the top of the
// current one. Only the skeleton moves, and flat boxes are quick to draw, so it keeps
// up with the finger. Once it lands, the real page is shown in one go.

static lv_obj_t *sheet = nullptr;   // the sliding skeleton, under the header bar
static int sheet_target = -1;       // page the skeleton belongs to; -1 when none
static bool sheet_from_right = true;   // which side the sheet comes in from
static int32_t sheet_x = 0;         // where the sheet is (LVGL only works out positions when it draws)

// Copy the boxes of a page onto the sheet: same places, colours, corners and borders
static void skeleton_copy(lv_obj_t *from, lv_obj_t *page, int depth) {
    uint32_t n = lv_obj_get_child_count(from);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *o = lv_obj_get_child(from, i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_opa_t bg = lv_obj_get_style_bg_opa(o, LV_PART_MAIN);
        int32_t bw = lv_obj_get_style_border_width(o, LV_PART_MAIN);
        lv_opa_t bo = lv_obj_get_style_border_opa(o, LV_PART_MAIN);
        if (bg > LV_OPA_10 || (bw > 0 && bo > LV_OPA_10)) {
            lv_area_t a, pa;
            lv_obj_get_coords(o, &a);
            lv_obj_get_coords(page, &pa);
            lv_obj_t *r = lv_obj_create(sheet);
            lv_obj_remove_style_all(r);
            lv_obj_remove_flag(r, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_set_pos(r, a.x1 - pa.x1, a.y1 - pa.y1 - BAR_H);
            lv_obj_set_size(r, lv_area_get_width(&a), lv_area_get_height(&a));
            lv_obj_set_style_radius(r, lv_obj_get_style_radius(o, LV_PART_MAIN), 0);
            lv_obj_set_style_bg_color(r, lv_obj_get_style_bg_color(o, LV_PART_MAIN), 0);
            lv_obj_set_style_bg_opa(r, bg, 0);
            if (bw > 0) {
                lv_obj_set_style_border_width(r, bw, 0);
                lv_obj_set_style_border_color(r, lv_obj_get_style_border_color(o, LV_PART_MAIN), 0);
                lv_obj_set_style_border_opa(r, bo, 0);
            }
        }
        if (depth < 3) skeleton_copy(o, page, depth + 1);
    }
}

static void sheet_prepare(int page) {
    lv_obj_clean(sheet);
    skeleton_copy(lv_obj_get_child(tileview, page), lv_obj_get_child(tileview, page), 0);
    sheet_target = page;
    lv_obj_remove_flag(sheet, LV_OBJ_FLAG_HIDDEN);
}

static void sheet_hide() {
    lv_obj_add_flag(sheet, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(sheet);
    sheet_target = -1;
}

static void sheet_x_cb(void *o, int32_t x) { sheet_x = x; lv_obj_set_x((lv_obj_t *)o, x); }

static void sheet_landed(lv_anim_t *a) {
    if (sheet_x == 0) {   // arrived: show the real page
        lv_tileview_set_tile_by_index(tileview, sheet_target, 0, LV_ANIM_OFF);
        set_dots(sheet_target);
    }
    sheet_hide();
}

// Slide the sheet from where it is to x, quicker the less there is to go
static void sheet_slide_to(int32_t x) {
    int32_t from = sheet_x;
    int32_t dist = LV_ABS(x - from);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, sheet);
    lv_anim_set_exec_cb(&a, sheet_x_cb);
    lv_anim_set_values(&a, from, x);
    lv_anim_set_duration(&a, LV_MAX(80, dist * 280 / W));
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, sheet_landed);
    lv_anim_start(&a);
}

static bool sheet_moving() { return sheet && sheet_target >= 0; }

void ui_go_page_now(int page) {
    if (sheet_moving()) { lv_anim_delete(sheet, sheet_x_cb); sheet_hide(); }
    lv_tileview_set_tile_by_index(tileview, page, 0, LV_ANIM_OFF);
    set_dots(page);
}

void ui_go_page(int page) {
    if (!tileview || page < 0 || page >= N_PAGES || sheet_moving()) return;
    int cur = current_page();
    if (page == cur) return;
    if (lv_screen_active() != main_scr) { ui_go_page_now(page); return; }
    sheet_prepare(page);
    sheet_from_right = page > cur;
    sheet_x_cb(sheet, sheet_from_right ? W : -W);
    sheet_slide_to(0);
}

// Watches every touch. A drag that is mostly sideways becomes a page swipe: the
// press on whatever was under the finger is cancelled and the sheet follows it.
static bool swipe_hook(lv_indev_t *indev, bool down, int x, int y) {
    enum { IDLE, WATCHING, IGNORING, SWIPING };
    static int state = IDLE;
    static int x0, y0, from, lastx, lastx2;
    static uint32_t lastt, lastt2;

    if (!down) {
        bool was = state == SWIPING;
        state = IDLE;
        if (!was) return false;
        if (!sheet_moving()) return true;
        // Let go: finish if it's most of the way, or was flicked that way
        int32_t sx = sheet_x;
        int32_t vel = (lastt != lastt2) ? (lastx - lastx2) * 1000 / (int32_t)(lastt - lastt2) : 0;   // px/s
        bool forward = sheet_from_right;
        bool done = forward ? (sx < W * 2 / 3 || vel < -W) : (sx > -W * 2 / 3 || vel > W);
        if (forward && vel > W / 2) done = false;
        if (!forward && vel < -W / 2) done = false;
        sheet_slide_to(done ? 0 : (forward ? W : -W));
        return true;
    }

    if (state == IDLE) {
        // A fresh touch. Swipes only on the main pages with nothing open over them.
        bool ok = tileview && lv_screen_active() == main_scr && !sheet_moving() &&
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
        from = current_page();
        // The pages go round: left from the last page comes back to the first
        int target = (from + (dx < 0 ? 1 : -1) + N_PAGES) % N_PAGES;
        sheet_from_right = dx < 0;
        // Take the finger over: whatever was pressed is let go without a click
        lv_obj_t *pressed = indev->pointer.act_obj;
        if (pressed) lv_obj_send_event(pressed, LV_EVENT_PRESS_LOST, indev);
        lv_indev_reset(indev, NULL);
        sheet_prepare(target);
        x0 = x;   // the sheet's edge starts at the screen edge
        state = SWIPING;
        lastx = lastx2 = x;
        lastt = lastt2 = lv_tick_get();
    }

    // Swiping: the sheet's leading edge follows the finger
    if (!sheet_moving()) { state = IGNORING; return false; }   // the screen was rebuilt
    bool forward = sheet_from_right;
    int32_t sx = (forward ? W : -W) + (x - x0);
    sx = forward ? LV_CLAMP(0, sx, W) : LV_CLAMP(-W, sx, 0);
    sheet_x_cb(sheet, sx);
    if (x != lastx) { lastx2 = lastx; lastt2 = lastt; lastx = x; lastt = lv_tick_get(); }
    return true;
}

static void build() {
    lv_obj_t *scr = main_scr;
    if (sheet) lv_anim_delete(sheet, sheet_x_cb);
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
    lv_obj_t *page_obj[N_PAGES];
    for (int i = 0; i < N_PAGES; i++) {
        page_obj[i] = lv_tileview_add_tile(tileview, i, 0, LV_DIR_HOR);
        lv_obj_remove_flag(page_obj[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    lv_obj_remove_flag(tileview, LV_OBJ_FLAG_SCROLLABLE);   // swipes are handled by swipe_hook

    // The sliding skeleton, above the pages but under the header bar and page dots
    sheet = lv_obj_create(scr);
    lv_obj_remove_style_all(sheet);
    lv_obj_add_style(sheet, &st_screen, 0);
    lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);   // solid, so the page under it isn't redrawn
    lv_obj_set_size(sheet, W, H - BAR_H);
    lv_obj_set_pos(sheet, W, BAR_H);
    lv_obj_add_flag(sheet, LV_OBJ_FLAG_CLICKABLE);   // taps while it moves land on nothing
    lv_obj_remove_flag(sheet, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(sheet, LV_OBJ_FLAG_HIDDEN);
    sheet_target = -1;

    // Header bar
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_add_style(bar, &st_bar, 0);
    lv_obj_set_size(bar, W, BAR_H);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    char up[NAME_LEN];
    int i = 0;
    for (; cfg.title[i] && i < NAME_LEN - 1; i++) up[i] = toupper((unsigned char)cfg.title[i]);
    up[i] = 0;
    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, up);
    lv_obj_set_style_text_font(title, F->heading, 0);
    lv_obj_set_style_text_letter_space(title, px(4), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, M + px(2), 0);

    // Right of the title, left of the gear: a warning (a unit with no signal, a lost
    // layout) or, when there's none, the battery reading.
    int slot_w = W - px(72) - (M - px(16)) - px(300);
    alert_lbl = lv_label_create(bar);
    lv_obj_set_style_text_font(alert_lbl, F->heading, 0);
    lv_obj_set_style_text_color(alert_lbl, lv_color_hex(0xFF6B5A), 0);
    lv_obj_set_style_text_align(alert_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_width(alert_lbl, slot_w);
    lv_label_set_long_mode(alert_lbl, LV_LABEL_LONG_DOT);
    lv_obj_align(alert_lbl, LV_ALIGN_RIGHT_MID, -(M - px(16)) - px(72), 0);
    batt_lbl = lv_label_create(bar);
    lv_obj_set_style_text_font(batt_lbl, F->heading, 0);
    lv_obj_set_style_text_align(batt_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_width(batt_lbl, slot_w);
    lv_obj_align(batt_lbl, LV_ALIGN_RIGHT_MID, -(M - px(16)) - px(72), 0);
    // Tap the reading for the battery page
    lv_obj_add_flag(batt_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(batt_lbl, px(12));
    lv_obj_set_style_opa(batt_lbl, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_add_event_cb(batt_lbl, [](lv_event_t *) { ui_go_page(1); }, LV_EVENT_CLICKED, NULL);
    show_header_right();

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

    // Page dots, small, in the margin at the bottom of the screen; each can be tapped
    for (int i = 0; i < N_PAGES; i++) {
        lv_obj_t *hit = lv_obj_create(scr);
        lv_obj_remove_style_all(hit);
        lv_obj_set_size(hit, px(36), M);
        lv_obj_align(hit, LV_ALIGN_BOTTOM_MID, (i - 1) * px(36), 0);
        lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(hit, [](lv_event_t *e) { ui_go_page((int)(intptr_t)lv_event_get_user_data(e)); },
                            LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *d = lv_obj_create(hit);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, px(8), px(8));
        lv_obj_align(d, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(0xA9B4C0), 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        dots[i] = hit;
    }
    set_dots(0);

    // "TEST DATA" beside the title while made-up readings are showing
    lv_obj_update_layout(bar);
    test_lbl = lv_label_create(bar);
    lv_label_set_text(test_lbl, "TEST DATA");
    lv_obj_set_style_text_font(test_lbl, F->heading, 0);
    lv_obj_set_style_text_color(test_lbl, lv_color_hex(0xFFB020), 0);
    lv_obj_align_to(test_lbl, title, LV_ALIGN_OUT_RIGHT_MID, px(20), 0);
    if (!test_shown) lv_obj_add_flag(test_lbl, LV_OBJ_FLAG_HIDDEN);

    layout(page_obj[0], BAR_H + M_TOP);
    pages_build(page_obj[1], page_obj[2], BAR_H + M_TOP);
}

void ui_set_test_data(bool on) {
    test_shown = on;
    if (!test_lbl) return;
    if (on) lv_obj_remove_flag(test_lbl, LV_OBJ_FLAG_HIDDEN);
    else    lv_obj_add_flag(test_lbl, LV_OBJ_FLAG_HIDDEN);
}

// Call twice a second: live values on the pages, and back to the switches after
// two minutes untouched on another page or a chart.
// Show or hide the timer outline and tag on each switch
static void show_timers() {
    for (int i = 0; i < cfg.n; i++) {
        if (!btns[i] || !timer_tags[i]) continue;
        bool on = sun_timer_armed(i);
        if (on == timer_shown[i]) continue;
        timer_shown[i] = on;
        if (on) { lv_obj_add_state(btns[i], LV_STATE_USER_4); lv_obj_remove_flag(timer_tags[i], LV_OBJ_FLAG_HIDDEN); }
        else    { lv_obj_remove_state(btns[i], LV_STATE_USER_4); lv_obj_add_flag(timer_tags[i], LV_OBJ_FLAG_HIDDEN); }
    }
}

void ui_tick() {
    pages_refresh();
    show_timers();
    if (lv_display_get_inactive_time(NULL) < 120000) return;
    if (chart_is_open()) chart_close();
    if (current_page() != 0) ui_go_page(0);
}

lv_obj_t *ui_main_screen() { return main_scr; }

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
    main_scr = scr;
    lv_obj_add_style(scr, &st_screen, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    pages_init(F->small, F->heading, F->text, F->gear, &panel_font_36, &panel_font_44, W, H);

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

static void show_header_right() {
    if (!alert_lbl || !batt_lbl) return;
    lv_label_set_text(alert_lbl, alert_text);
    lv_label_set_text(batt_lbl, batt_text);
    if (alert_text[0]) lv_obj_add_flag(batt_lbl, LV_OBJ_FLAG_HIDDEN);
    else               lv_obj_remove_flag(batt_lbl, LV_OBJ_FLAG_HIDDEN);
}

void ui_set_alert(const char *text) {
    if (!strcmp(text, alert_text)) return;
    strlcpy(alert_text, text, sizeof(alert_text));
    show_header_right();
}

void ui_set_battery(const char *text) {
    if (!strcmp(text, batt_text)) return;
    strlcpy(batt_text, text, sizeof(batt_text));
    show_header_right();
}

void ui_rebuild() {
    close_confirm();
    close_detail();
    build();
}

void ui_set_state(int circuit, CircuitState s) {
    if (circuit < 0 || circuit >= cfg.n) return;
    lv_obj_t *btn = btns[circuit];
    // A tap flips the button at once, before the unit reports back, so compare the button
    // as drawn too: if the command was lost, the next refresh puts the button back.
    bool want_checked = (s == CS_ON || s == CS_FAULT || s == CS_BYPASS);
    if (!btn || (st[circuit] == s && lv_obj_has_state(btn, LV_STATE_CHECKED) == want_checked)) return;
    bool wake = (s == CS_FAULT || s == CS_NOSIGNAL || s == CS_DUPLICATE);
    if (wake && st[circuit] != s) board_wake();   // a new problem: light the screen so it's seen
    st[circuit] = s;
    if (want_checked) lv_obj_add_state(btn, LV_STATE_CHECKED);
    else              lv_obj_remove_state(btn, LV_STATE_CHECKED);
    if (s == CS_FAULT) lv_obj_add_state(btn, LV_STATE_USER_1);
    else               lv_obj_remove_state(btn, LV_STATE_USER_1);
    if (s == CS_OFF_FAULT) lv_obj_add_state(btn, LV_STATE_USER_2);
    else                   lv_obj_remove_state(btn, LV_STATE_USER_2);
    if (s == CS_NOSIGNAL || s == CS_DUPLICATE) lv_obj_add_state(btn, LV_STATE_USER_3);
    else                                       lv_obj_remove_state(btn, LV_STATE_USER_3);

    // The button says what is wrong; press and hold says why. Small buttons get only a
    // corner mark: the stripes, outline or fading already say it.
    lv_obj_t *tag = tags[circuit];
    bool big = tag_big[circuit];
    const char *text = nullptr;
    switch (s) {
        case CS_FAULT:
        case CS_OFF_FAULT: text = big ? LV_SYMBOL_WARNING " FAULT" : LV_SYMBOL_WARNING; break;
        case CS_BYPASS:    text = big ? "BYPASS" : "BYP"; break;
        case CS_NOSIGNAL:  text = big ? "NO SIGNAL" : nullptr; break;
        case CS_DUPLICATE: text = big ? "DUPLICATE ID" : nullptr; break;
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
