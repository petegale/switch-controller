#include "pages.h"
#include "bmv.h"
#include "history.h"
#include <Arduino.h>
#include <math.h>
#include <time.h>

LV_FONT_DECLARE(panel_font_60);   // digits, V and %: the battery voltage and tank levels
LV_FONT_DECLARE(panel_font_75);   // the same, for the 5"

static const lv_font_t *f_small, *f_heading, *f_text, *f_big, *f_val_s, *f_val_l;
static int W = 800, H = 480;
static int px(int v) { return (v * H + 240) / 480; }

// Page colours, from the switch panel's palette
static bool night = false;
static uint32_t c_bg, c_card, c_panel, c_line, c_text, c_label, c_on, c_alert, c_alarm_text, c_trough, c_rate_line;

// ===================================================================== pages

static lv_obj_t *batt_msg = nullptr;

static const int MAX_TANKS = 6;
// Each tile is a tank: a deep shade up to the level, a bright line at the level and a gridline
// every 20%. The lines stop short of the text, so nothing runs through it.
static const int TANK_LINES = 4;
struct TankCol { lv_obj_t *box, *name, *surf, *line[TANK_LINES], *pct, *litres; int slot; char drawn[72]; };
static TankCol tc[MAX_TANKS];
static lv_obj_t *tanks_page = nullptr, *tanks_msg = nullptr;
static int tanks_shown = -1;
static int page_top = 0;
static int M = 28, M_BOT = 40, G = 21;   // margins and gap, from the switch panel

void pages_init(const lv_font_t *small, const lv_font_t *heading, const lv_font_t *text,
                const lv_font_t *big, const lv_font_t *value_s, const lv_font_t *value_l, int w, int h) {
    f_small = small; f_heading = heading; f_text = text; f_big = big; f_val_s = value_s; f_val_l = value_l;
    W = w; H = h;
}

static void restyle();

void pages_palette(bool n, uint32_t bg, uint32_t card, uint32_t panel, uint32_t line, uint32_t text,
                   uint32_t label, uint32_t accent, uint32_t alert,
                   uint32_t alarm_text, uint32_t trough, uint32_t rate) {
    night = n; c_bg = bg; c_card = card; c_panel = panel; c_line = line; c_alarm_text = alarm_text; c_trough = trough; c_rate_line = rate; c_text = text; c_label = label; c_on = accent; c_alert = alert;
    restyle();
}

static lv_obj_t *message(lv_obj_t *parent, int top) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, W - px(80));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, f_text, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, top + px(120));
    return l;
}

// Battery page, laid out by importance (Gestalt: size, position, proximity, common region):
//  1. Voltage, top left, in the largest type; with
//  2. current under it in the same panel (which way, and the watts): together they're
//     what the battery is doing now.
//  3. State of charge, top right: %, a fill bar, time left and Ah used.
//  4. Starter battery (the BMV's aux input), small, only if the BMV has one.
// Tap a figure for its history chart. An alarm is a banner across the top, not a
// tile, and outlines the voltage and current panel.
struct Stat { lv_obj_t *box, *cap, *val, *sub; };
struct BTile { lv_obj_t *box; Stat st; int metric; };
enum { BT_V, BT_A, BT_SOC, BT_AUX, BT_N };
static BTile bt[BT_N];
static lv_obj_t *b_alarm, *b_alarm_lbl, *b_left, *b_bar, *b_fill;
static int b_top = 0;
static int b_layout = -1;          // alarm and aux shown, as last laid out

static void open_metric(lv_event_t *e) { chart_open((int)(intptr_t)lv_event_get_user_data(e)); }

static lv_obj_t *plain(lv_obj_t *p) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void make_btile(BTile &t, lv_obj_t *p, const char *cap, const lv_font_t *vf, int metric, bool sub) {
    t.metric = metric;
    t.box = lv_obj_create(p);
    lv_obj_remove_style_all(t.box);
    lv_obj_set_style_bg_opa(t.box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(t.box, px(8), 0);
    lv_obj_set_style_clip_corner(t.box, true, 0);
    lv_obj_set_style_border_width(t.box, 1, 0);
    lv_obj_remove_flag(t.box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(t.box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(t.box, open_metric, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)metric);

    // The figures
    t.st.box = plain(t.box);
    lv_obj_set_size(t.st.box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_align(t.st.box, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_flex_flow(t.st.box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(t.st.box, px(24), 0);
    lv_obj_set_style_pad_ver(t.st.box, px(18), 0);
    lv_obj_set_style_pad_row(t.st.box, px(8), 0);
    t.st.cap = lv_label_create(t.st.box);
    lv_label_set_text(t.st.cap, cap);
    lv_obj_set_style_text_font(t.st.cap, f_heading, 0);
    lv_obj_set_style_text_letter_space(t.st.cap, px(2), 0);
    t.st.val = lv_label_create(t.st.box);
    lv_label_set_text(t.st.val, "--");
    lv_obj_set_style_text_font(t.st.val, vf, 0);
    t.st.sub = lv_label_create(t.st.box);
    lv_label_set_text(t.st.sub, "");
    lv_obj_set_style_text_font(t.st.sub, f_heading, 0);
    if (!sub) lv_obj_add_flag(t.st.sub, LV_OBJ_FLAG_HIDDEN);
}

static void build_battery(lv_obj_t *p, int top) {
    b_top = top;
    b_layout = -1;

    b_alarm = lv_obj_create(p);
    lv_obj_remove_style_all(b_alarm);
    lv_obj_set_style_bg_opa(b_alarm, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b_alarm, px(8), 0);
    lv_obj_remove_flag(b_alarm, LV_OBJ_FLAG_SCROLLABLE);
    b_alarm_lbl = lv_label_create(b_alarm);
    lv_obj_set_style_text_font(b_alarm_lbl, f_big, 0);   // this one has the warning triangle
    lv_obj_center(b_alarm_lbl);
    lv_obj_add_flag(b_alarm, LV_OBJ_FLAG_HIDDEN);

    // Voltage much the largest, the same as the tank levels; the rest one size, 60% of it
    const lv_font_t *first = H >= 600 ? &panel_font_75 : &panel_font_60;
    const lv_font_t *second = H >= 600 ? &lv_font_montserrat_44 : &lv_font_montserrat_36;
    // Voltage and current share one panel; each is its own tap target, lit when pressed
    b_left = plain(p);
    lv_obj_set_style_bg_opa(b_left, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b_left, px(8), 0);
    lv_obj_set_style_clip_corner(b_left, true, 0);
    make_btile(bt[BT_V], b_left, "VOLTAGE", first, HM_VOLTS, false);
    make_btile(bt[BT_A], b_left, "CURRENT", second, HM_AMPS, true);
    for (int k : { BT_V, BT_A }) {
        lv_obj_set_style_bg_opa(bt[k].box, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(bt[k].box, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_radius(bt[k].box, 0, 0);
        lv_obj_set_style_border_width(bt[k].box, 0, 0);
    }
    make_btile(bt[BT_SOC], p, "STATE OF CHARGE", second, HM_SOC, true);
    // The fill bar, between the % and the time left
    b_bar = plain(bt[BT_SOC].st.box);
    lv_obj_move_to_index(b_bar, 2);
    lv_obj_set_size(b_bar, LV_PCT(100), px(16));
    lv_obj_set_style_margin_top(b_bar, px(6), 0);
    lv_obj_set_style_margin_bottom(b_bar, px(6), 0);
    lv_obj_set_style_bg_opa(b_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b_bar, px(6), 0);
    lv_obj_set_style_clip_corner(b_bar, true, 0);
    b_fill = plain(b_bar);
    lv_obj_set_height(b_fill, LV_PCT(100));
    lv_obj_set_style_bg_opa(b_fill, LV_OPA_COVER, 0);
    make_btile(bt[BT_AUX], p, "STARTER BATTERY", second, HM_AUX, false);

    batt_msg = message(p, top);
    lv_label_set_text(batt_msg, "No battery monitor set up.\nAdd the BMV's key on the setup page\n(gear, then Set up from phone).");
}

// Place the tiles: the banner pushes everything down; with no aux, current and charge share the right
static void layout_battery(bool alarm, bool aux) {
    int key = alarm * 2 + aux;
    if (key == b_layout) return;
    b_layout = key;
    int alarmH = px(52);
    int y = b_top;
    if (alarm) {
        lv_obj_set_pos(b_alarm, M, y);
        lv_obj_set_size(b_alarm, W - 2 * M, alarmH);
        lv_obj_remove_flag(b_alarm, LV_OBJ_FLAG_HIDDEN);
        y += alarmH + G;
    } else {
        lv_obj_add_flag(b_alarm, LV_OBJ_FLAG_HIDDEN);
    }
    int h = H - M_BOT - y;
    int lw = (W - 2 * M - G) / 2;
    int rx = M + lw + G, rw = W - M - rx;
    lv_obj_set_pos(b_left, M, y);
    lv_obj_set_size(b_left, lw, h);
    lv_obj_set_style_border_width(b_left, alarm ? 3 : 1, 0);
    lv_obj_set_style_border_color(b_left, lv_color_hex(alarm ? c_alert : c_line), 0);
    int vh = h * (alarm ? 52 : 58) / 100;   // an alarm leaves less height: the current needs its share
    lv_obj_set_pos(bt[BT_V].box, 0, 0);
    lv_obj_set_size(bt[BT_V].box, LV_PCT(100), vh);
    lv_obj_set_pos(bt[BT_A].box, 0, vh);
    lv_obj_set_size(bt[BT_A].box, LV_PCT(100), h - vh);
    int sh = aux ? (h - G) * 68 / 100 : h;
    lv_obj_set_pos(bt[BT_SOC].box, rx, y);
    lv_obj_set_size(bt[BT_SOC].box, rw, sh);
    if (aux) {
        lv_obj_set_pos(bt[BT_AUX].box, rx, y + sh + G);
        lv_obj_set_size(bt[BT_AUX].box, rw, h - sh - G);
        lv_obj_remove_flag(bt[BT_AUX].box, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(bt[BT_AUX].box, LV_OBJ_FLAG_HIDDEN);
    }
}

static uint32_t tank_colour(uint8_t type) {
    if (night) return c_on;
    switch (type) {
        case 0: case 6: return 0xE0A030;   // fuel, gasoline: amber
        case 1:         return 0x5FB4E8;   // fresh water: blue
        case 4:         return 0xB07030;   // oil
        default:        return 0xA39A86;   // waste, black water, live well
    }
}

static void tank_clicked(lv_event_t *e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (tc[k].slot >= 0) chart_open(HM_TANK0 + tc[k].slot);
}

static void build_tanks(lv_obj_t *p, int top) {
    tanks_page = p;
    page_top = top;
    for (int k = 0; k < MAX_TANKS; k++) {
        TankCol &t = tc[k];
        t.slot = -1;
        t.box = lv_obj_create(p);
        lv_obj_remove_style_all(t.box);
        lv_obj_set_style_bg_opa(t.box, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(t.box, px(8), 0);
        lv_obj_set_style_border_width(t.box, 1, 0);
        lv_obj_set_style_bg_grad_dir(t.box, LV_GRAD_DIR_VER, 0);   // both stops at the level: a sharp edge
        lv_obj_remove_flag(t.box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(t.box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t.box, tank_clicked, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)k);
        for (int i = 0; i <= TANK_LINES; i++) {
            lv_obj_t *&l = i < TANK_LINES ? t.line[i] : t.surf;
            l = plain(t.box);
            lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
        }
        t.name = lv_label_create(t.box);
        lv_label_set_long_mode(t.name, LV_LABEL_LONG_DOT);
        t.pct = lv_label_create(t.box);
        t.litres = lv_label_create(t.box);
        lv_obj_add_flag(t.box, LV_OBJ_FLAG_HIDDEN);
    }
    tanks_msg = message(p, top);
    lv_label_set_text(tanks_msg, "No tank levels heard on NMEA 2000.");
}

// Place the tiles for n tanks, centred
static void layout_tanks(int n) {
    int w = n ? (W - 2 * M - (n - 1) * G) / n : 0;
    w = min(w, (W - 2 * M - G) / 2);   // two or more fill the width; one takes half of it
    int x0 = (W - (n * w + (n - 1) * G)) / 2;
    int h = H - page_top - M_BOT;
    for (int k = 0; k < MAX_TANKS; k++) {
        TankCol &t = tc[k];
        if (k >= n) { lv_obj_add_flag(t.box, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_remove_flag(t.box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(t.box, x0 + k * (w + G), page_top);
        lv_obj_set_size(t.box, w, h);
    }
}

void pages_build(lv_obj_t *battery_page, lv_obj_t *tanks, int top, int side, int bottom, int gap) {
    M = side; M_BOT = bottom; G = gap;
    build_battery(battery_page, top);
    build_tanks(tanks, top);
    tanks_shown = -1;
    restyle();
    pages_refresh();
}

static void restyle() {
    if (b_alarm) {
        for (BTile &t : bt) {
            lv_obj_set_style_bg_color(t.box, lv_color_hex(c_panel), 0);
            lv_obj_set_style_bg_color(t.box, lv_color_mix(lv_color_hex(c_label), lv_color_hex(c_panel), LV_OPA_30), LV_STATE_PRESSED);
            lv_obj_set_style_border_color(t.box, lv_color_hex(c_line), 0);
            lv_obj_set_style_text_color(t.box, lv_color_hex(c_text), 0);
            lv_obj_set_style_text_color(t.st.cap, lv_color_hex(c_label), 0);
            lv_obj_set_style_text_color(t.st.sub, lv_color_hex(c_label), 0);
        }
        lv_obj_set_style_bg_color(b_left, lv_color_hex(c_panel), 0);
        lv_obj_set_style_bg_color(b_bar, lv_color_hex(c_trough), 0);
        lv_obj_set_style_bg_color(b_alarm, lv_color_hex(c_alert), 0);
        lv_obj_set_style_text_color(b_alarm_lbl, lv_color_hex(c_alarm_text), 0);
    }
    if (batt_msg) lv_obj_set_style_text_color(batt_msg, lv_color_hex(c_label), 0);
    if (tanks_msg) lv_obj_set_style_text_color(tanks_msg, lv_color_hex(c_label), 0);
    for (TankCol &t : tc) {
        if (!t.box) continue;
        lv_obj_set_style_text_color(t.box, lv_color_hex(c_text), 0);
        lv_obj_set_style_bg_color(t.box, lv_color_hex(c_panel), 0);
        lv_obj_set_style_border_color(t.box, lv_color_hex(c_line), 0);
    }
    b_layout = -1;      // and the outline
    tanks_shown = -1;   // redraw the tanks on the next refresh
}

static void set_text(lv_obj_t *l, const char *t) {
    if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
}

static void refresh_battery() {
    if (!batt_msg) return;
    bool setUp = boat_battery_set_up();
    if (!setUp) {
        for (lv_obj_t *o : { b_left, bt[BT_SOC].box, bt[BT_AUX].box }) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(b_alarm, LV_OBJ_FLAG_HIDDEN);
        b_layout = -1;
        lv_obj_remove_flag(batt_msg, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(batt_msg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(b_left, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(bt[BT_SOC].box, LV_OBJ_FLAG_HIDDEN);

    BmvData d;
    uint32_t age;
    char b[48];
    if (!bmv_data(d, age)) {
        layout_battery(false, false);
        for (BTile &t : bt) set_text(t.st.val, "--");
        set_text(bt[BT_A].st.sub, "Waiting for the BMV");
        set_text(bt[BT_SOC].st.sub, "");
        return;
    }
    bool aux = d.aux_type != 3;
    layout_battery(d.alarm != 0, aux);

    // Voltage, then current: the word says which way, so colour isn't the only cue
    snprintf(b, sizeof(b), "%.2f V", d.volts); set_text(bt[BT_V].st.val, b);
    float a = fabsf(d.amps) < 0.05f ? 0 : d.amps;
    snprintf(b, sizeof(b), "%+.1f A", a); set_text(bt[BT_A].st.val, b);
    if (a == 0) snprintf(b, sizeof(b), "no current");
    else snprintf(b, sizeof(b), "%s, %.0f W", a > 0 ? "charging" : "discharging", fabsf(a * d.volts));
    set_text(bt[BT_A].st.sub, b);

    // State of charge, with time left and Ah used
    if (isnan(d.soc)) { set_text(bt[BT_SOC].st.val, "--"); lv_obj_set_width(b_fill, 0); }
    else {
        snprintf(b, sizeof(b), "%.0f%%", d.soc); set_text(bt[BT_SOC].st.val, b);
        lv_obj_set_width(b_fill, lv_pct((int)LV_CLAMP(0, d.soc + 0.5f, 100)));
        lv_obj_set_style_bg_color(b_fill, lv_color_hex(d.soc < 20 ? c_alert : c_on), 0);
    }
    char ttg[24] = "", used[24] = "";
    if (d.ttg_min >= 60 * 24 * 10) snprintf(ttg, sizeof(ttg), "%ld days left", (long)(d.ttg_min / 1440));
    else if (d.ttg_min >= 0) snprintf(ttg, sizeof(ttg), "%ldh %02ldm left", (long)(d.ttg_min / 60), (long)(d.ttg_min % 60));
    if (!isnan(d.consumed_ah)) snprintf(used, sizeof(used), "%.1f Ah used", fabsf(d.consumed_ah));
    snprintf(b, sizeof(b), "%s%s%s", ttg, ttg[0] && used[0] ? ", " : "", used);
    set_text(bt[BT_SOC].st.sub, b);

    // Starter battery (or whatever the aux input measures)
    if (aux) {
        static const char *CAP[] = { "STARTER BATTERY", "MIDPOINT", "TEMPERATURE" };
        set_text(bt[BT_AUX].st.cap, CAP[d.aux_type]);
        if (isnan(d.aux)) set_text(bt[BT_AUX].st.val, "--");
        else { snprintf(b, sizeof(b), d.aux_type == 2 ? "%.1f °C" : "%.2f V", d.aux); set_text(bt[BT_AUX].st.val, b); }
    }

    if (d.alarm) {
        snprintf(b, sizeof(b), LV_SYMBOL_WARNING "  Battery alarm: %s", bmv_alarm_name(d.alarm));
        set_text(b_alarm_lbl, b);
    }
}

static int text_w(const char *s, const lv_font_t *f) {
    lv_point_t p;
    lv_text_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

static void refresh_tanks() {
    if (!tanks_page) return;
    TankInfo t[MAX_TANKS];
    int n = boat_tanks(t, MAX_TANKS);
    bool moved = n != tanks_shown;
    if (moved) {
        layout_tanks(n);
        if (n) lv_obj_add_flag(tanks_msg, LV_OBJ_FLAG_HIDDEN);
        else   lv_obj_remove_flag(tanks_msg, LV_OBJ_FLAG_HIDDEN);
        lv_obj_update_layout(tanks_page);
    }
    tanks_shown = n;
    if (!n) return;

    // The largest text that fits every tank, so they all match
    int w = lv_obj_get_width(tc[0].box) - 2, h = lv_obj_get_height(tc[0].box) - 2;   // inside the outline
    int pad = n < 4 ? px(20) : px(10), room = w - 2 * pad;
    const lv_font_t *big[] = { H >= 600 ? &panel_font_75 : &panel_font_60, f_val_l, f_val_s, f_text };
    const lv_font_t *mid[] = { f_text, f_heading, f_small };
    int fb = 0, fn = 0, fl = 0;
    while (fb < 3 && text_w("100%", big[fb]) > room) fb++;
    char litres[MAX_TANKS][32];
    for (int k = 0; k < n; k++) {
        litres[k][0] = 0;
        if (t[k].capacity_l > 0) snprintf(litres[k], sizeof(litres[k]), "%.0f of %.0f L", t[k].capacity_l * t[k].level / 100, t[k].capacity_l);
        char full[32];   // sized as if full, so it doesn't change size with the level
        snprintf(full, sizeof(full), "%.0f of %.0f L", t[k].capacity_l, t[k].capacity_l);
        while (fl < 2 && text_w(full, mid[fl]) > room) fl++;
        while (fn < 1 && text_w(t[k].name, mid[fn]) > room) fn++;   // longer still: dots
    }
    for (int k = 0; k < n; k++)   // still too long: just what's in it
        if (text_w(litres[k], mid[fl]) > room) snprintf(litres[k], sizeof(litres[k]), "%.0f L", t[k].capacity_l * t[k].level / 100);
    int nameH = lv_font_get_line_height(mid[fn]), bigH = lv_font_get_line_height(big[fb]), litH = lv_font_get_line_height(mid[fl]);

    for (int k = 0; k < n; k++) {
        TankCol &c = tc[k];
        c.slot = t[k].slot;
        float lv = t[k].level < 0 ? 0 : t[k].level > 100 ? 100 : t[k].level;
        int stop = 255 - (int)(lv * 2.55f + 0.5f), level = (h + 2) * stop / 256;
        char pct[12], now[sizeof(c.drawn)];
        snprintf(pct, sizeof(pct), "%.0f%%", t[k].level);
        snprintf(now, sizeof(now), "%d %d %s %s %s", stop, t[k].type, pct, litres[k], t[k].name);
        if (!moved && !strcmp(now, c.drawn)) continue;   // nothing to redraw
        strcpy(c.drawn, now);

        lv_color_t bright = lv_color_hex(tank_colour(t[k].type));
        lv_color_t deep = lv_color_mix(bright, lv_color_hex(c_bg), night ? 75 : 95);
        lv_obj_set_style_bg_main_stop(c.box, stop, 0);
        lv_obj_set_style_bg_grad_stop(c.box, stop, 0);
        lv_obj_set_style_bg_grad_color(c.box, deep, 0);

        bool lit = litres[k][0];
        int nameY = px(14), pctY = h - px(14) - (lit ? litH + px(5) : 0) - bigH;
        lv_obj_set_style_text_font(c.name, mid[fn], 0);
        lv_obj_set_style_text_font(c.pct, big[fb], 0);
        lv_obj_set_style_text_font(c.litres, mid[fl], 0);
        lv_obj_set_size(c.name, room, nameH);
        lv_obj_set_pos(c.name, pad, nameY);
        lv_obj_set_pos(c.pct, pad, pctY);
        lv_obj_set_pos(c.litres, pad, pctY + bigH + px(5));
        set_text(c.name, t[k].name);
        set_text(c.pct, pct);
        set_text(c.litres, litres[k]);

        int nameW = LV_MIN(text_w(t[k].name, mid[fn]), room), pctW = text_w(pct, big[fb]), litW = text_w(litres[k], mid[fl]);
        auto place = [&](lv_obj_t *l, int y, int th, lv_color_t col) {
            int x0 = 0, x1 = w, r = px(8);
            if (y < r || y + th > h - r) { x0 = r; x1 = w - r; }   // clear of the rounded corners
            if (y + th > nameY && y < nameY + nameH) x0 = pad + nameW + px(12);
            if (y + th > pctY && y < pctY + bigH) x0 = pad + pctW + px(12);
            if (lit && y + th > pctY + bigH && y < h - px(12)) x0 = LV_MAX(x0, pad + litW + px(12));
            lv_obj_set_pos(l, x0, LV_CLAMP(0, y, h - th));
            lv_obj_set_size(l, LV_MAX(x1 - x0, 0), th);
            lv_obj_set_style_bg_color(l, col, 0);
        };
        for (int i = 0; i < TANK_LINES; i++) {
            int y = h * (i + 1) / (TANK_LINES + 1);
            place(c.line[i], y, 1, y < level ? lv_color_hex(c_line) : lv_color_mix(bright, deep, LV_OPA_40));
        }
        place(c.surf, level - 1, px(4), bright);
    }
}

static void refresh_chart();
static uint32_t chartRefreshAt = 0;

void pages_refresh() {
    refresh_battery();
    refresh_tanks();
    if (chart_is_open() && millis() - chartRefreshAt > 30000) refresh_chart();   // the hour in progress moves
}

// ===================================================================== chart
// Same layout and behaviour as the sensor hub's 4.3B display, scaled to this screen.

static uint32_t C_BG, C_PANEL, C_BORDER, C_TEXT, C_DIM, C_FILL, C_WARN;

static void chart_colours() {
    C_BG = c_bg; C_PANEL = c_card; C_BORDER = c_line; C_DIM = c_label; C_FILL = c_on;
    C_TEXT = c_text;
    C_WARN = c_rate_line;   // the rate line: apart from the columns
}

static const int MAXC = 30;
static lv_obj_t *cscr = nullptr, *c_title, *c_prev, *c_next, *c_winlbl, *c_chart, *c_rate, *c_msg;
static lv_obj_t *c_probe, *c_pwhen, *c_pval, *c_prate, *c_legend, *c_leg2, *c_legsw2;
static lv_obj_t *c_laxis[6], *c_raxis[6];
static lv_chart_series_t *c_ser, *c_rser;
static int32_t c_pts[MAXC], c_rpts[MAXC];
static int16_t c_raw[MAXC];
static int c_metric = 0, c_count = 24, c_offset = 0, c_pressed = -1;
static HistWindow c_window = HW_24H;
static uint32_t c_newest = 0;
static float c_capacity = 0;   // litres, for tank rates; 0 = rates in %
static bool c_has_rate = false;

static const char *MONTHS[12] = { "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };

static const char *bucket_name() { return c_window == HW_30D ? "day" : c_window == HW_1Y ? "month" : "hour"; }
static const char *window_name() { return c_window == HW_30D ? "30 DAYS" : c_window == HW_1Y ? "1 YEAR" : "24 HOURS"; }

static void metric_title(int m, char *buf, size_t n) {
    if (m == HM_SOC) { snprintf(buf, n, "State of charge"); return; }
    if (m == HM_VOLTS) { snprintf(buf, n, "Battery voltage"); return; }
    if (m == HM_AMPS) { snprintf(buf, n, "Battery current"); return; }
    if (m == HM_AUX) { snprintf(buf, n, "Starter battery"); return; }
    TankInfo t[MAX_TANKS];
    int cnt = boat_tanks(t, MAX_TANKS);
    for (int k = 0; k < cnt; k++) if (HM_TANK0 + t[k].slot == m) { snprintf(buf, n, "%s", t[k].name); c_capacity = t[k].capacity_l; return; }
    snprintf(buf, n, "Tank");
}

static void fmt_value(char *b, size_t n, int16_t raw) {
    float v = raw / HIST_SCALE[c_metric];
    if (c_metric == HM_VOLTS || c_metric == HM_AUX) snprintf(b, n, "%.2f V", v);
    else if (c_metric == HM_AMPS) snprintf(b, n, "%+.1f A", v);
    else snprintf(b, n, "%.0f%%", v);
}

static void bucket_when(char *out, size_t n, int idx) {
    int back = c_count - 1 - idx;
    if (!c_newest) {   // no time yet: hours since power-on
        back += c_offset;
        if (back == 0) snprintf(out, n, "this hour");
        else snprintf(out, n, "%d hour%s ago", back, back == 1 ? "" : "s");
        return;
    }
    if (c_window == HW_24H) {
        time_t t = c_newest - back * 3600;
        struct tm lt;
        localtime_r(&t, &lt);   // UK time, with summer time
        snprintf(out, n, "%02d:00", lt.tm_hour);
    } else if (c_window == HW_30D) {
        int y, m, d;
        days_to_ymd(c_newest / 86400 - back, y, m, d);
        snprintf(out, n, "%d %s", d, MONTHS[(m - 1) % 12]);
    } else {
        int y, m, d;
        days_to_ymd(c_newest / 86400, y, m, d);
        int mm = y * 12 + (m - 1) - back;
        snprintf(out, n, "%s %d", MONTHS[mm % 12], mm / 12);
    }
}

static void chart_pressing(lv_event_t *) {
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    lv_area_t a;
    lv_obj_get_content_coords(c_chart, &a);
    int plotW = lv_area_get_width(&a);
    if (plotW <= 0) return;
    int rel = pt.x - a.x1;
    if (rel < 0) rel = 0;
    if (rel >= plotW) rel = plotW - 1;
    int id = rel * c_count / plotW;
    char when[24], val[24], rate[32] = "";
    bucket_when(when, sizeof(when), id);
    if (c_raw[id] == HIST_NO_DATA) {
        snprintf(val, sizeof(val), "no data");
    } else {
        fmt_value(val, sizeof(val), c_raw[id]);
        if (c_has_rate && c_rpts[id] != LV_CHART_POINT_NONE)
            snprintf(rate, sizeof(rate), "%+.1f %s/%s", c_rpts[id] / 10.0f, c_capacity > 0 ? "L" : "%", bucket_name());
    }
    lv_label_set_text(c_pwhen, when);
    lv_label_set_text(c_pval, val);
    lv_label_set_text(c_prate, rate);
    if (rate[0]) lv_obj_remove_flag(c_prate, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c_prate, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(c_probe, LV_OBJ_FLAG_HIDDEN);
    if (c_pressed != id) { c_pressed = id; lv_obj_invalidate(c_chart); }
}

static void chart_released(lv_event_t *) {
    lv_obj_add_flag(c_probe, LV_OBJ_FLAG_HIDDEN);
    if (c_pressed >= 0) { c_pressed = -1; lv_obj_invalidate(c_chart); }
}

// The column under the finger is drawn in the text colour
static void chart_draw_task(lv_event_t *e) {
    if (c_pressed < 0) return;
    lv_draw_task_t *t = lv_event_get_draw_task(e);
    lv_draw_dsc_base_t *b = (lv_draw_dsc_base_t *)lv_draw_task_get_draw_dsc(t);
    if (!b || b->part != LV_PART_ITEMS || (int)b->id2 != c_pressed) return;
    if (lv_draw_task_get_type(t) == LV_DRAW_TASK_TYPE_FILL) {
        lv_draw_fill_dsc_t *f = lv_draw_task_get_fill_dsc(t);
        if (f) f->color = lv_color_hex(C_TEXT);
    }
}

static int max_offset() {
    int depth = c_window == HW_24H ? 31 * 24 : c_window == HW_30D ? 400 : 13;
    return depth > c_count ? depth - c_count : 0;
}

static void update_pagers() {
    if (c_offset <= 0) lv_obj_add_state(c_next, LV_STATE_DISABLED); else lv_obj_remove_state(c_next, LV_STATE_DISABLED);
    if (c_offset >= max_offset()) lv_obj_add_state(c_prev, LV_STATE_DISABLED); else lv_obj_remove_state(c_prev, LV_STATE_DISABLED);
}

static void set_axis(lv_obj_t **labels, int32_t lo, int32_t hi, bool rate) {
    for (int k = 0; k < 6; k++) {
        int32_t v = hi - (hi - lo) * k / 5;
        char b[16];
        if (rate) snprintf(b, sizeof(b), "%.1f", v / 10.0f);
        else {
            float f = v / HIST_SCALE[c_metric];
            if (c_metric == HM_VOLTS || c_metric == HM_AUX) snprintf(b, sizeof(b), "%.1f", f);
            else snprintf(b, sizeof(b), "%.0f", f);
        }
        lv_label_set_text(labels[k], b);
    }
}

static void refresh_chart() {
    chartRefreshAt = millis();
    c_count = hist_columns(c_window);
    lv_chart_set_point_count(c_chart, c_count);
    lv_chart_set_point_count(c_rate, c_count);
    bool timeKnown = hist_series(c_metric, c_window, c_offset, c_raw, c_count, c_newest);
    int valid = 0;
    int32_t lo = INT32_MAX, hi = INT32_MIN;
    for (int i = 0; i < c_count; i++) {
        if (c_raw[i] == HIST_NO_DATA) { c_pts[i] = LV_CHART_POINT_NONE; continue; }
        c_pts[i] = c_raw[i];
        valid++;
        if (c_raw[i] < lo) lo = c_raw[i];
        if (c_raw[i] > hi) hi = c_raw[i];
    }
    bool pct = c_metric == HM_SOC || c_metric >= HM_TANK0;
    if (pct) { lo = 0; hi = 1000; }
    else if (valid) {
        if (c_metric == HM_AMPS) { if (lo > 0) lo = 0; if (hi < 0) hi = 0; }   // keep zero on the axis
        if (hi <= lo) hi = lo + 1;
        int32_t pad = (hi - lo) / 10 + 1;
        lo -= pad; hi += pad;
    }
    if (valid) { lv_chart_set_range(c_chart, LV_CHART_AXIS_PRIMARY_Y, lo, hi); set_axis(c_laxis, lo, hi, false); }

    // Rate of change per column, for levels (state of charge and tanks): x10 so tenths survive
    c_has_rate = pct;
    int32_t mag = 0;
    for (int i = 0; i < c_count; i++) {
        c_rpts[i] = LV_CHART_POINT_NONE;
        if (!c_has_rate || i == 0 || c_raw[i] == HIST_NO_DATA || c_raw[i - 1] == HIST_NO_DATA) continue;
        float units = (c_raw[i] - c_raw[i - 1]) / HIST_SCALE[c_metric];
        if (c_metric >= HM_TANK0 && c_capacity > 0) units *= c_capacity / 100;
        int32_t r = (int32_t)lroundf(units * 10);
        if (r > 30000) r = 30000;
        if (r < -30000) r = -30000;
        c_rpts[i] = r;
        if (abs(r) > mag) mag = abs(r);
    }
    if (mag < 10) mag = 10;
    lv_chart_set_range(c_rate, LV_CHART_AXIS_SECONDARY_Y, -mag, mag);
    set_axis(c_raxis, -mag, mag, true);
    lv_chart_refresh(c_chart);
    lv_chart_refresh(c_rate);

    char b[64];
    if (c_has_rate) {
        snprintf(b, sizeof(b), "rate %s per %s", c_capacity > 0 && c_metric >= HM_TANK0 ? "L" : "%", bucket_name());
        lv_label_set_text(c_leg2, b);
        lv_obj_remove_flag(c_leg2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(c_legsw2, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(c_leg2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(c_legsw2, LV_OBJ_FLAG_HIDDEN);
    }
    snprintf(b, sizeof(b), "%s per %s", c_metric == HM_AMPS ? "mean" : "level", bucket_name());
    lv_label_set_text(lv_obj_get_child(c_legend, 1), b);
    lv_label_set_text(c_winlbl, window_name());
    update_pagers();

    bool show = valid > 0;
    lv_obj_t *parts[] = { c_chart, c_rate, c_legend };
    for (lv_obj_t *o : parts) { if (show) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
    for (int k = 0; k < 6; k++) {
        if (show) { lv_obj_remove_flag(c_laxis[k], LV_OBJ_FLAG_HIDDEN); } else lv_obj_add_flag(c_laxis[k], LV_OBJ_FLAG_HIDDEN);
        if (show && c_has_rate) lv_obj_remove_flag(c_raxis[k], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c_raxis[k], LV_OBJ_FLAG_HIDDEN);
    }
    if (show) lv_obj_add_flag(c_msg, LV_OBJ_FLAG_HIDDEN);
    else {
        lv_label_set_text(c_msg, timeKnown ? "No data for this period"
            : "Dates show once the time is known:\nfrom the chartplotter, the internet,\nor opening the setup page.");
        lv_obj_remove_flag(c_msg, LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *ctrl_button(const char *text, int w, lv_event_cb_t cb, lv_obj_t **lbl = nullptr) {
    lv_obj_t *b = lv_button_create(cscr);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, w, px(56));
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_PANEL), 0);
    lv_obj_set_style_radius(b, px(8), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(C_BORDER), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(C_FILL), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_set_style_border_opa(b, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_set_style_text_opa(b, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, f_heading, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(C_TEXT), 0);
    lv_obj_center(l);
    if (lbl) *lbl = l;
    return b;
}

static lv_obj_t *swatch(lv_obj_t *parent, uint32_t col, int w, int h) {
    lv_obj_t *s = lv_obj_create(parent);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, w, h);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s, lv_color_hex(col), 0);
    return s;
}

static lv_obj_t *small_label(lv_obj_t *parent, uint32_t col) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f_heading, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, "");
    return l;
}

static void build_chart() {
    chart_colours();
    cscr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(cscr, lv_color_hex(C_BG), 0);
    lv_obj_remove_flag(cscr, LV_OBJ_FLAG_SCROLLABLE);

    // Back: an arrow at the top left, then the title
    lv_obj_t *back = ctrl_button(LV_SYMBOL_LEFT, px(72), [](lv_event_t *) { chart_close(); });
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, px(20), px(14));
    c_title = lv_label_create(cscr);
    lv_obj_set_style_text_font(c_title, f_big, 0);
    lv_obj_set_style_text_color(c_title, lv_color_hex(C_TEXT), 0);
    lv_obj_align(c_title, LV_ALIGN_TOP_LEFT, px(20 + 72 + 16), px(26));

    // ◀ span ▶ grouped at the right: which span, and which period
    int pageW = px(58), winW = px(170), gap = G;
    c_next = ctrl_button(LV_SYMBOL_RIGHT, pageW, [](lv_event_t *) {
        c_offset -= c_count / 2; if (c_offset < 0) c_offset = 0; refresh_chart(); });
    lv_obj_align(c_next, LV_ALIGN_TOP_RIGHT, -px(20), px(14));
    lv_obj_t *win = ctrl_button(window_name(), winW, [](lv_event_t *) {
        c_window = (HistWindow)((c_window + 1) % 3); c_offset = 0; refresh_chart(); }, &c_winlbl);
    lv_obj_align(win, LV_ALIGN_TOP_RIGHT, -px(20) - pageW - gap, px(14));
    c_prev = ctrl_button(LV_SYMBOL_LEFT, pageW, [](lv_event_t *) {
        c_offset += c_count / 2; if (c_offset > max_offset()) c_offset = max_offset(); refresh_chart(); });
    lv_obj_align(c_prev, LV_ALIGN_TOP_RIGHT, -px(20) - pageW - gap - winW - gap, px(14));

    // The chart: columns, with the rate line on a second chart stacked exactly on it
    int axisW = px(60), margin = px(16), inset = px(6);
    int cw = W - 2 * (axisW + margin), ch = H - px(84) - px(52);
    for (int k = 0; k < 2; k++) {
        lv_obj_t *c = lv_chart_create(cscr);
        lv_obj_set_size(c, cw, ch);
        lv_obj_align(c, LV_ALIGN_BOTTOM_MID, 0, -px(52));
        lv_obj_set_style_pad_left(c, inset, 0);
        lv_obj_set_style_pad_right(c, inset, 0);
        lv_obj_set_style_pad_top(c, 0, 0);
        lv_obj_set_style_pad_bottom(c, 0, 0);
        lv_obj_set_style_radius(c, 0, 0);
        lv_obj_set_style_size(c, 0, 0, LV_PART_INDICATOR);   // no point dots
        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_chart_set_point_count(c, 24);
        if (k == 0) {
            c_chart = c;
            lv_chart_set_type(c, LV_CHART_TYPE_BAR);
            lv_chart_set_div_line_count(c, 6, 0);
            lv_obj_set_style_bg_color(c, lv_color_hex(C_PANEL), 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(c, lv_color_hex(C_BORDER), 0);
            lv_obj_set_style_border_width(c, 2, 0);
            lv_obj_set_style_line_color(c, lv_color_hex(C_BORDER), LV_PART_MAIN);
            lv_obj_set_style_line_width(c, 3, LV_PART_ITEMS);
            lv_obj_set_style_pad_column(c, px(4), LV_PART_MAIN);
            c_ser = lv_chart_add_series(c, lv_color_hex(C_FILL), LV_CHART_AXIS_PRIMARY_Y);
            lv_chart_set_ext_y_array(c, c_ser, c_pts);
            // Drag across to read a column: a drag here is a read, never a scroll
            lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_remove_flag(c, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLL_CHAIN);
            lv_obj_add_event_cb(c, chart_pressing, LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(c, chart_pressing, LV_EVENT_PRESSING, NULL);
            lv_obj_add_event_cb(c, chart_released, LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(c, chart_released, LV_EVENT_PRESS_LOST, NULL);
            lv_obj_add_flag(c, LV_OBJ_FLAG_SEND_DRAW_TASK_EVENTS);
            lv_obj_add_event_cb(c, chart_draw_task, LV_EVENT_DRAW_TASK_ADDED, NULL);
        } else {
            c_rate = c;
            lv_chart_set_type(c, LV_CHART_TYPE_LINE);
            lv_chart_set_div_line_count(c, 0, 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(c, 2, 0);
            lv_obj_set_style_border_opa(c, LV_OPA_TRANSP, 0);
            lv_obj_set_style_line_width(c, 3, LV_PART_ITEMS);
            lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
            c_rser = lv_chart_add_series(c, lv_color_hex(C_WARN), LV_CHART_AXIS_SECONDARY_Y);
            lv_chart_set_ext_y_array(c, c_rser, c_rpts);
        }
    }

    // Axis numbers: level on the left, rate on the right
    lv_obj_update_layout(cscr);
    lv_area_t a;
    lv_obj_get_coords(c_chart, &a);
    int top = a.y1 + 2, span = lv_area_get_height(&a) - 4;
    int lh = lv_font_get_line_height(f_heading);
    for (int k = 0; k < 6; k++) {
        int y = top + span * k / 5 - lh / 2;
        c_laxis[k] = small_label(cscr, C_DIM);
        lv_obj_set_width(c_laxis[k], axisW - px(8));
        lv_obj_set_style_text_align(c_laxis[k], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(c_laxis[k], a.x1 - axisW, y);
        c_raxis[k] = small_label(cscr, C_WARN);
        lv_obj_set_pos(c_raxis[k], a.x2 + px(8), y);
    }

    // Readout under the finger: when, value, and that column's own rate
    c_probe = lv_obj_create(cscr);
    lv_obj_remove_style_all(c_probe);
    lv_obj_set_size(c_probe, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(c_probe, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c_probe, lv_color_hex(C_PANEL), 0);
    lv_obj_set_style_border_width(c_probe, 2, 0);
    lv_obj_set_style_border_color(c_probe, lv_color_hex(C_FILL), 0);
    lv_obj_set_style_pad_all(c_probe, px(8), 0);
    lv_obj_set_style_pad_column(c_probe, px(16), 0);
    lv_obj_set_flex_flow(c_probe, LV_FLEX_FLOW_ROW);
    lv_obj_align(c_probe, LV_ALIGN_TOP_MID, 0, px(96));
    lv_obj_remove_flag(c_probe, LV_OBJ_FLAG_CLICKABLE);
    c_pwhen = small_label(c_probe, C_TEXT);
    c_pval = small_label(c_probe, C_FILL);
    c_prate = small_label(c_probe, C_WARN);
    lv_obj_add_flag(c_probe, LV_OBJ_FLAG_HIDDEN);

    // Legend, so the two colours aren't a guess
    c_legend = lv_obj_create(cscr);
    lv_obj_remove_style_all(c_legend);
    lv_obj_set_size(c_legend, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c_legend, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c_legend, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(c_legend, px(8), 0);
    lv_obj_align(c_legend, LV_ALIGN_BOTTOM_MID, 0, -px(12));
    swatch(c_legend, C_FILL, px(14), px(14));
    small_label(c_legend, C_DIM);
    c_legsw2 = swatch(c_legend, C_WARN, px(22), px(3));
    lv_obj_set_style_margin_left(c_legsw2, px(24), 0);
    c_leg2 = small_label(c_legend, C_DIM);

    c_msg = lv_label_create(cscr);
    lv_obj_set_style_text_font(c_msg, f_text, 0);
    lv_obj_set_style_text_color(c_msg, lv_color_hex(C_DIM), 0);
    lv_obj_set_style_text_align(c_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(c_msg, LV_ALIGN_CENTER, 0, px(20));
}

void chart_open(int metric) {
    if (cscr) { lv_obj_delete(cscr); cscr = nullptr; }
    c_metric = metric;
    c_window = HW_24H;
    c_offset = 0;
    c_pressed = -1;
    c_capacity = 0;
    build_chart();
    char t[32];
    metric_title(metric, t, sizeof(t));
    lv_label_set_text(c_title, t);
    refresh_chart();
    lv_screen_load(cscr);
}

bool chart_is_open() { return cscr && lv_screen_active() == cscr; }

void chart_close() {
    if (!cscr) return;
    lv_screen_load(ui_main_screen());
    lv_obj_delete_async(cscr);
    cscr = nullptr;
}
