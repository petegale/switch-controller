#include <Arduino.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <lvgl.h>
#include <N2kMessages.h>
#include <ArduinoJson.h>
#include "board.h"
#include "net.h"
#include "ui.h"
#include "panel_config.h"
#include "unit_msg.h"
#include "web.h"
#include "n2k_twai.h"
#include "bmv.h"
#include "history.h"
#include "pages.h"
#include "units.h"
#include "rules.h"
#include "sun_off.h"
#include "alerts.h"

#define FW_VERSION "0.5.0"   // sent to other devices on the network

// NMEA 2000: taps go out as PGN 127502 (Switch Bank Control) to the switch unit
// whose bank instance matches the circuit's unit. The switches show what the
// units report in PGN 127501, not what was tapped: On, Off, Fault (reported as
// Error) or No signal (the unit hasn't been heard for NOSIGNAL_MS).
//
// Rules (interlocks, linked circuits, auto-off timers) run here, on what the units
// report, so they apply however a circuit was switched, as long as this screen is on.

static const int PIN_CAN_TX = 15;   // 4.3B and 5B
static const int PIN_CAN_RX = 16;

// Backlight off after this long with no touch; the next touch wakes it.
static const uint32_t SCREEN_SLEEP_MS = 10UL * 60 * 1000;

tNMEA2000_twai NMEA2000(PIN_CAN_TX, PIN_CAN_RX);
Preferences prefs;   // brightness, colours, N2K address and Wi-Fi password, kept across restarts

static const unsigned long TransmitMessages[] = { 127502L, PGN_SETTINGS, 0 };
static const unsigned long ReceiveMessages[]  = { 127501L, PGN_SETTINGS, 127505L, 126992L, 129025L, 129029L, 0 };

static bool autoNight;   // night mode when it gets dark
bool testMode = false;   // made-up battery, tanks and history; the switch stays on across restarts

// ---------- tanks and time (sent by the sensor hub and the chartplotter) ----------

struct Tank { bool used; uint8_t type, instance; float level, capacity; uint32_t at; };
static const int MAX_TANKS = 6;
static const uint32_t TANK_STALE_MS = 60000;
static Tank tanks[MAX_TANKS];

static void tank_heard(uint8_t type, uint8_t instance, float level, float capacity) {
    Tank *t = nullptr;
    for (Tank &k : tanks) if (k.used && k.type == type && k.instance == instance) t = &k;
    for (Tank &k : tanks) if (!t && (!k.used || millis() - k.at > 10 * TANK_STALE_MS)) t = &k;
    if (!t) return;
    *t = { true, type, instance, level, capacity, millis() ? millis() : 1 };
}

static void on_tank(const tN2kMsg &msg) {
    if (testMode) return;
    unsigned char inst; tN2kFluidType type; double level, cap;
    if (!ParseN2kPGN127505(msg, inst, type, level, cap) || N2kIsNA(level) || type > 6) return;
    tank_heard(type, inst, level, N2kIsNA(cap) ? 0 : cap);
}

static void on_time(const tN2kMsg &msg) {
    unsigned char sid; uint16_t days; double secs; tN2kTimeSource src;
    if (!ParseN2kPGN126992(msg, sid, days, secs, src) || N2kIsNA(secs) || days == 0xFFFF) return;
    hist_bus_time((uint32_t)days * 86400UL + (uint32_t)secs);
}

int boat_tanks(TankInfo *out, int max) {
    static const char *NAMES[] = { "Fuel", "Fresh water", "Grey water", "Live well", "Oil", "Black water", "Petrol" };
    static const uint8_t ORDER[] = { 1, 0, 6, 2, 5, 4, 3 };   // fresh water first, then fuel, then waste
    int n = 0;
    for (uint8_t type : ORDER) {
        int same = 0;
        for (const Tank &t : tanks) same += t.used && t.type == type && millis() - t.at < TANK_STALE_MS;
        for (int inst = 0; inst < 256 && n < max; inst++) {
            for (const Tank &t : tanks) {
                if (!t.used || t.type != type || t.instance != inst || millis() - t.at >= TANK_STALE_MS) continue;
                TankInfo &o = out[n++];
                o.type = t.type; o.instance = t.instance; o.level = t.level; o.capacity_l = t.capacity;
                o.slot = hist_tank_slot(t.type, t.instance);
                if (same > 1) snprintf(o.name, sizeof(o.name), "%s %u", NAMES[type], t.instance + 1);
                else snprintf(o.name, sizeof(o.name), "%s", NAMES[type]);
            }
        }
    }
    return n;
}

bool boat_battery_set_up() { return bmv_configured() || testMode; }

static void on_message(const tN2kMsg &msg) {
    if (msg.PGN == 127501L) on_status(msg);
    else if (msg.PGN == PGN_SETTINGS) on_settings(msg);
    else if (msg.PGN == 127505L) on_tank(msg);
    else if (msg.PGN == 126992L) on_time(msg);
    else if (msg.PGN == 129025L || msg.PGN == 129029L) on_position(msg);
}

// Ask units we've heard, but whose settings we don't know, for them
static void n2k_begin() {
    uint32_t unique = (uint32_t)(ESP.getEfuseMac() >> 24) & 0x1FFFFF;   // the MAC's last 3 bytes: the first 3 are the maker's
    char serial[16];
    snprintf(serial, sizeof(serial), "%06lX", (unsigned long)unique);

    NMEA2000.SetN2kCANSendFrameBufSize(150);
    NMEA2000.SetN2kCANReceiveFrameBufSize(150);
    NMEA2000.SetProductInformation(serial, 1002, "Switch Panel", FW_VERSION, "ESP32-S3-Touch-LCD", 1);
    // Class 120 Display, function 130 Display; 2046 = no registered manufacturer
    NMEA2000.SetDeviceInformation(unique, 130, 120, 2046);
    NMEA2000.SetMode(tNMEA2000::N2km_ListenAndNode, prefs.getUChar("addr", 30));
    NMEA2000.EnableForward(false);
    NMEA2000.ExtendTransmitMessages(TransmitMessages);
    NMEA2000.ExtendReceiveMessages(ReceiveMessages);
    NMEA2000.SetMsgHandler(on_message);
    if (!NMEA2000.Open()) Log.println("NMEA 2000 open failed");
}

// ---------- the setup panel and page ----------

static void print_memory(const char *when) {
    Log.printf("Memory %s: internal %u free (largest %u), PSRAM %u free\n", when,
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

bool on_setup_open() { print_memory("before Wi-Fi"); return web_start(); }
void on_setup_close() { web_stop(); }
const char *setup_ssid() { return web_ssid(); }
const char *setup_password() { return web_password(); }
const char *setup_url() { return web_url(); }
const char *setup_home_wifi() { return web_on_home() ? net_ssid() : nullptr; }

void panel_state_json(String &out) {
    JsonDocument d;
    config_to_json(cfg, d["config"].to<JsonObject>());
    d["rev"] = config_rev();
    JsonArray arr = d["units"].to<JsonArray>();
    uint32_t now = millis();
    for (const Unit &u : units) {
        if (!u.used) continue;
        JsonObject o = arr.add<JsonObject>();
        o["id"] = u.id;
        o["addr"] = u.addr;
        o["age"] = u.lastSeen ? (now - u.lastSeen) / 1000.0 : 9999;
        JsonArray ch = o["ch"].to<JsonArray>();
        for (int c = 1; c <= highest_channel(unit_channels(&u)); c++) {
            uint32_t bit = 1u << (c - 1);
            ch.add(board_lost(&u, c) ? "fault" : !(u.avail & bit) ? "-" : (u.fault & bit) ? "fault" : (u.on & bit) ? "on" : "off");
        }
        if (u.settingsKnown) o["sense"] = u.sense;
        else o["sense"] = nullptr;
        o["jumper"] = u.jumper;
        o["duplicate"] = unit_dup(&u);
        if (u.alarmCh) { o["alarm"]["unit"] = u.alarmUnit; o["alarm"]["ch"] = u.alarmCh; }
    }
    JsonObject b = d["bmv"].to<JsonObject>();
    b["set"] = bmv_configured();
    float v, a;
    uint32_t age;
    if (bmv_reading(v, a, age)) { b["v"] = v; b["a"] = a; b["age"] = age / 1000.0; }
    b["show"] = prefs.getUChar("bmvshow", SHOW_V | SHOW_A);
    JsonObject w = d["wifi"].to<JsonObject>();
    w["ssid"] = net_ssid();
    w["connected"] = net_connected();
    w["ip"] = net_ip();
    w["host"] = net_host();
    d["test"] = testMode;
    d["night"] = autoNight;
    d["clockbatt"] = clockBattBad;
    serializeJson(d, out);
}

bool panel_apply_config(const String &json, uint32_t rev, bool &old, char *err, size_t errlen) {
    // Made from a layout that has changed since, on another phone say: saving it would undo that
    old = rev != config_rev();
    if (old) { snprintf(err, errlen, "The layout was changed somewhere else"); return false; }
    static PanelCfg *room = (PanelCfg *)heap_caps_malloc(sizeof(PanelCfg), MALLOC_CAP_SPIRAM);   // too big for the stack
    if (!room) { snprintf(err, errlen, "Out of memory"); return false; }
    PanelCfg &next = *room;
    if (!config_from_json(json.c_str(), json.length(), next, err, errlen)) return false;
    if (!config_rules_ok(next, err, errlen)) return false;
    for (int i = 0; i < next.n; i++) {
        if (!is_alarm(next.c[i].unit, next.c[i].ch)) continue;
        snprintf(err, errlen, "%s: unit %u channel %u is the fault alarm", next.c[i].name, next.c[i].unit, next.c[i].ch);
        return false;
    }
    // Fault marks stay with their circuit when the order changes
    bool latched[MAX_CIRCUITS] = {};
    uint8_t why[MAX_CIRCUITS] = {};
    uint32_t at[MAX_CIRCUITS] = {};
    for (int i = 0; i < next.n; i++) {
        int j = config_find(next.c[i].unit, next.c[i].ch);
        if (j >= 0) { latched[i] = faultLatched[j]; why[i] = faultWhy[j]; at[i] = faultAt[j]; }
    }
    // Saved before it's used: if saving fails, the buttons and what they switch both stay as they were
    if (!config_save(next)) { snprintf(err, errlen, "Couldn't save to the screen's memory"); return false; }
    cfg = next;
    Log.printf("Layout saved: %u circuits\n", cfg.n);
    for (Failed &f : failed) if (f.used && f.why != BY_TEST && config_find(f.unit, f.ch) < 0) f.used = false;
    memset(tappedAt, 0, sizeof(tappedAt));
    memset(resetAt, 0, sizeof(resetAt));
    memcpy(faultLatched, latched, sizeof(latched));
    memcpy(faultWhy, why, sizeof(why));
    memcpy(faultAt, at, sizeof(at));
    ui_rebuild();
    refresh_states();
    return true;
}

bool panel_set_bmv_key(const char *key, char *err, size_t errlen) {
    String k = key;
    k.trim();
    k.replace(" ", "");
    k.toLowerCase();
    if (!bmv_set_key(k.c_str())) { snprintf(err, errlen, "The key is 32 letters and digits (0-9, a-f)"); return false; }
    prefs.putString("bmvkey", k);
    Log.printf("Battery monitor key %s\n", k.length() ? "saved" : "cleared");
    return true;
}

bool panel_set_bmv_show(int bits, char *err, size_t errlen) {
    if (bits < 0 || bits > SHOW_ALL) { snprintf(err, errlen, "Bad choice"); return false; }
    prefs.putUChar("bmvshow", bits);
    return true;
}

// The battery reading for the header bar, with the items chosen on the setup page,
// such as "85%  12.8V  +2.1A"; nothing if there isn't a recent reading.
static void update_battery() {
    BmvData d;
    uint32_t age;
    char text[48] = "";
    if (bmv_data(d, age)) {
        uint8_t show = prefs.getUChar("bmvshow", SHOW_V | SHOW_A);
        float a = fabsf(d.amps) < 0.05f ? 0 : d.amps;   // no "-0.0A"
        int n = 0;
        auto add = [&](const char *fmt, auto... args) {
            if (n) n += snprintf(text + n, sizeof(text) - n, "  ");
            if (n < (int)sizeof(text)) n += snprintf(text + n, sizeof(text) - n, fmt, args...);
        };
        if ((show & SHOW_SOC) && !isnan(d.soc)) add("%.0f%%", d.soc);
        if (show & SHOW_V) add("%.1fV", d.volts);
        if (show & SHOW_A) add("%+.1fA", a);
        if (show & SHOW_W) add("%+.0fW", a * d.volts);
        if ((show & SHOW_TTG) && d.ttg_min >= 0) add("%ldh%02ldm", (long)(d.ttg_min / 60), (long)(d.ttg_min % 60));
    }
    ui_set_battery(text);
}

// ---------- test data ----------

static void test_tick() {
    if (!testMode) return;
    float t = millis() / 1000.0f;
    BmvData d;
    d.amps = 4.2f + 2.5f * sinf(t / 23);
    d.volts = 13.2f + 0.04f * d.amps;
    d.soc = 78 + 3 * sinf(t / 300);
    d.consumed_ah = -38.5f + sinf(t / 300) * 5;
    d.ttg_min = d.amps > 0 ? -1 : 1270;
    d.aux_type = 0;
    d.aux = 12.71f;
    d.alarm = 0;
    bmv_inject(d);
    tank_heard(0, 0, 54 + sinf(t / 200), 120);     // fuel, 120 L
    tank_heard(1, 0, 31 + sinf(t / 150), 200);     // fresh water, 200 L
}

void panel_set_test(bool on) {
    if (on == testMode) return;
    testMode = on;
    prefs.putBool("test", on);   // kept across restarts: an alert shows while on
    memset(tanks, 0, sizeof(tanks));
    hist_demo(on);
    test_tick();
    Log.printf("Test data %s\n", on ? "on: made-up battery, tanks and history" : "off");
}

void run_command(const char *line, bool usb) {
    if (!strcmp(line, "test on")) panel_set_test(true);
    else if (!strcmp(line, "test off")) panel_set_test(false);
    else if (!strcmp(line, "memory")) print_memory("now");
    else if (!strcmp(line, "restart")) { Log.println("Restarting"); delay(200); ESP.restart(); }
    else if (!strcmp(line, "sun")) sun_report();
    // Shown and changed over USB only: telnet isn't encrypted
    else if (!strcmp(line, "password") || !strncmp(line, "password ", 9)) {
        if (!usb) Log.println("Passwords are only shown and changed over USB");
        else if (line[8] && !net_set_update_password(line + 9)) Serial.println("Not changed: it needs 12 to 32 characters");
        else Serial.printf("Update password: %s\nLog (telnet) password: %s\n", net_update_password(), net_log_password());
    }
    else if (!strncmp(line, "position ", 9)) {
        float la, lo;
        if (sscanf(line + 9, "%f %f", &la, &lo) == 2) { save_position(la, lo, "a command"); sun_report(); }
        else Log.println("position <lat> <lon>, e.g. position 50.80 -1.29");
    }
    else if (!strcmp(line, "idletest")) {
        // Count redraws over 3 s with nothing touched
        board_perf_reset();
        lv_timer_t *t = lv_timer_create([](lv_timer_t *t) { Log.print("Idle 3 s: "); board_perf_report(); lv_timer_delete(t); }, 3000, NULL);
        (void)t;
    }
    else if (!strcmp(line, "pagetest")) {
        // Time a full redraw of each page, standing still
        for (int pg = 0; pg < 3; pg++) {
            ui_go_page_now(pg);
            lv_refr_now(NULL);
            board_perf_reset();
            for (int k = 0; k < 5; k++) { lv_obj_invalidate(lv_screen_active()); lv_refr_now(NULL); }
            Log.printf("Page %d: ", pg + 1);
            board_perf_report();
        }
        ui_go_page_now(0);
    }
    else if (!strcmp(line, "swipetest")) {
        // Page 1 -> 2 -> 3 -> 1, timing the drawing of each slide
        static int step;
        step = 0;
        ui_go_page(0);
        lv_timer_t *t = lv_timer_create([](lv_timer_t *t) {
            static const int pages[] = { 1, 2, 0 };
            if (step > 0) board_perf_report();
            if (step == 3) { lv_timer_delete(t); return; }
            board_perf_reset();
            lv_display_trigger_activity(NULL);   // otherwise the 2-minute idle return takes it back to the switches
            Log.printf("Page %d to %d\n", ui_current_page() + 1, pages[step] + 1);
            ui_go_page(pages[step++]);
        }, 1200, NULL);
        (void)t;
    }
    else if (line[0]) Log.println("Commands: test on, test off, memory, restart, swipetest, pagetest, idletest, sun, position <lat> <lon>, password and password <new one> (USB only)");
}

static void serial_commands() {
    static char line[64];
    static int len = 0;
    while (Serial.available()) {
        char c = Serial.read();
        if (c != '\n' && c != '\r') { if (len < (int)sizeof(line) - 1) line[len++] = c; continue; }
        line[len] = 0;
        run_command(line, true);
        len = 0;
    }
}

bool panel_set_sensing(int unit, int mask, char *err, size_t errlen) {
    Unit *u = (unit >= 0 && unit <= 252) ? unit_get(unit, false) : nullptr;
    if (!unit_live(u)) { snprintf(err, errlen, "Switch unit %d isn't on the bus", unit); return false; }
    if (mask < 0 || mask > 255) { snprintf(err, errlen, "Bad sensing value"); return false; }
    send_settings_msg(u->addr, SET_SENSING, u->id, mask);
    // Not shown as changed until the unit reports it back; ask again if that's lost
    u->settingsKnown = false;
    u->lastAsk = millis();
    Log.printf("Sensing for unit %d set to %02X\n", unit, mask);
    return true;
}

// Every unit is told: the one with the relay sounds it, and the others leave it to that one
bool panel_set_alarm(int unit, int ch, char *err, size_t errlen) {
    if (ch < 1 || ch > 9) { snprintf(err, errlen, "Bad channel"); return false; }
    if (ch == 9) unit = 0xFF;   // each unit's own buzzer
    else {
        const Unit *u = unit >= 0 && unit <= 252 ? unit_get(unit, false) : nullptr;
        if (!unit_live(u) || unit_dup(u)) { snprintf(err, errlen, "Switch unit %d isn't on the bus", unit); return false; }
        if (!u->alarmCh || !(unit_channels(u) & (1u << (ch - 1)))) { snprintf(err, errlen, "Unit %d can't do that: its firmware is too old", unit); return false; }
        CircuitRef ref = make_ref(unit, ch);
        for (int i = 0; i < cfg.n; i++) {
            const CircuitCfg &c = cfg.c[i];
            bool used = make_ref(c.unit, c.ch) == ref;
            for (int k = 0; k < c.n_off; k++) used |= c.off[k] == ref;
            for (int k = 0; k < c.n_with; k++) used |= c.with[k] == ref;
            if (used) { snprintf(err, errlen, "That channel is in use: %s", c.name); return false; }
        }
    }
    int told = 0;
    for (Unit &u : units) {
        if (!u.used || !unit_live(&u) || !u.alarmCh) continue;
        send_settings_msg(u.addr, SET_ALARM, u.id, unit, ch);
        u.settingsKnown = false;   // it reports back; ask again if that's lost
        u.lastAsk = millis();
        told++;
    }
    if (!told) { snprintf(err, errlen, "No switch unit with a fault alarm is on the bus"); return false; }
    if (ch == 9) Log.println("Fault alarm: the switch units' buzzers");
    else Log.printf("Fault alarm: unit %d channel %d\n", unit, ch);
    return true;
}

// ---------- settings ----------

void on_settings_changed(int brightness, ScreenMode mode) {
    static const char *NAMES[] = { "light", "dark", "night" };
    prefs.putInt("brightness", brightness);
    prefs.putInt("mode", mode);
    if (mode != MODE_NIGHT) prefs.putInt("day", mode);
    Log.printf("Settings saved: brightness %d%%, %s mode\n", brightness, NAMES[mode]);
}

// Up to 0.4.0 only night mode was saved, as "night"
static ScreenMode saved_mode() {
    int m = prefs.getInt("mode", prefs.getBool("night", false) ? MODE_NIGHT : MODE_LIGHT);
    return m == MODE_DARK || m == MODE_NIGHT ? (ScreenMode)m : MODE_LIGHT;
}

// Night mode comes on by itself when it gets dark, and at sunrise the screen goes back to Light or
// Dark, whichever was last chosen. Each happens once, so a choice made by hand lasts until the next.
struct Turn { uint32_t at; bool dark; };
static Turn turn;   // the last one acted on

static bool turn_due(Turn &t) {
    if (!autoNight || !sun_last_turn(t.at, t.dark)) return false;
    if (turn.at > hist_now()) turn = {};   // the clock was wrong then
    // The same one can move by a few minutes as the boat does
    return t.dark == turn.dark ? t.at > turn.at + 12 * 3600 : t.at > turn.at;
}

static ScreenMode turn_mode(const Turn &t) {
    return t.dark ? MODE_NIGHT : prefs.getInt("day", MODE_LIGHT) == MODE_DARK ? MODE_DARK : MODE_LIGHT;
}

static ScreenMode turn_done(const Turn &t) {
    turn = t;
    prefs.putBytes("turn", &turn, sizeof(turn));
    ScreenMode m = turn_mode(t);
    prefs.putInt("mode", m);
    Log.println(t.dark ? "It's dark: night mode" : "The sun is up: day colours");
    return m;
}

// The mode to start in, so that a screen turned on in the dark never lights up white
static ScreenMode first_mode() {
    ScreenMode m = saved_mode();
    if (!prefs.isKey("day")) prefs.putInt("day", m == MODE_NIGHT ? MODE_LIGHT : m);
    autoNight = prefs.getBool("autonight", true);
    if (prefs.getBytesLength("turn") == sizeof(turn)) prefs.getBytes("turn", &turn, sizeof(turn));
    Turn t;
    return turn_due(t) ? turn_done(t) : m;
}

static void check_night() {
    Turn t;
    if (!turn_due(t)) return;
    ScreenMode m = turn_mode(t);
    if (ui_set_mode(m)) turn_done(t);
}

void panel_set_auto_night(bool on) {
    autoNight = on;
    prefs.putBool("autonight", on);
    turn = {};   // if it's on again, it applies now
}

// Restart if loop() stops running for 15 s. Crashes already restart; this catches hangs,
// which would otherwise freeze the screen showing old states that look normal.
static void start_watchdog() {
    esp_task_wdt_config_t wdt = { .timeout_ms = 15000, .idle_core_mask = 1 << 0, .trigger_panic = true };
    esp_task_wdt_reconfigure(&wdt);
    enableLoopWDT();
}

void setup() {
    Serial.begin(115200);
    units_begin();
    // Times on charts in UK time, with summer time
    setenv("TZ", UK_TZ, 1);
    tzset();
    prefs.begin("panel", false);
    config_load();
    board_init();
    // The time and position first: they decide the colours to start in
    hist_begin();
    sun_begin();
    check_clock_battery();   // before the time is set, which clears the chip's record
    if (uint32_t t = board_rtc_read()) hist_set_time(t, "the clock chip");
    else Log.println("Clock chip not set yet (or no coin cell)");
    ui_create(prefs.getInt("brightness", 100), first_mode());
    web_init(prefs);
    net_begin(prefs);
    n2k_begin();
    if (prefs.isKey("bmvkey")) bmv_begin(prefs.getString("bmvkey", "").c_str());
    prefs.remove("draws");   // readings kept by the old current learning
    if (prefs.getBool("test", false)) panel_set_test(true);
    print_memory("at start");
    Log.println("Switch panel ready");
    start_watchdog();
}

void loop() {
    // Each call reads at most 20 frames; drawing can take a while, so catch up
    for (int k = 0; k < 4; k++) NMEA2000.ParseMessages();
    NMEA2000.checkBus();
    if (NMEA2000.ReadResetAddressChanged()) {
        prefs.putUChar("addr", NMEA2000.GetN2kSource());
        Log.printf("N2K address now %u\n", NMEA2000.GetN2kSource());
    }

    static uint32_t lastTick = 0;
    if (millis() - lastTick >= 500) {
        lastTick = millis();
        refresh_states();   // catches units going quiet
        check_timers();
        check_sun_off();
        check_night();
        check_test();
        test_tick();
        update_battery();
        ask_settings();
        ui_tick();
    }

    check_pending();

    // Readings into the history every 10 s (means per hour are kept)
    static uint32_t lastSample = 0;
    if (millis() - lastSample >= 10000) {
        lastSample = millis();
        BmvData d;
        uint32_t age;
        if (bmv_data(d, age)) {
            hist_sample(HM_SOC, d.soc);
            hist_sample(HM_VOLTS, d.volts);
            hist_sample(HM_AMPS, d.amps);
            if (d.aux_type != 3) hist_sample(HM_AUX, d.aux);
        }
        TankInfo t[MAX_TANKS];
        int n = boat_tanks(t, MAX_TANKS);
        for (int k = 0; k < n; k++) if (t[k].slot >= 0) hist_sample(HM_TANK0 + t[k].slot, t[k].level);
        hist_loop();
    }
    serial_commands();
    net_loop();

    if (web_page_loaded()) ui_setup_loaded();
    if (web_loop()) {
        Log.println("Setup page idle for 15 minutes");
        ui_close_setup();
    }

    board_check_sleep(SCREEN_SLEEP_MS);
    lv_timer_handler();
    delay(5);
}
