#include <Arduino.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <lvgl.h>
#include <N2kMessages.h>
#include <ArduinoJson.h>
#include "board.h"
#include "ui.h"
#include "panel_config.h"
#include "unit_msg.h"
#include "web.h"
#include "n2k_twai.h"

// NMEA 2000: taps go out as PGN 127502 (Switch Bank Control) to the switch unit
// whose bank instance matches the circuit's unit. The switches show what the
// units report in PGN 127501, not what was tapped: On, Off, Fault (reported as
// Error) or No signal (the unit hasn't been heard for NOSIGNAL_MS).
//
// Rules (interlocks, linked circuits, auto-off timers) run here, on what the units
// report, so they apply however a circuit was switched, as long as this screen is on.

static const int PIN_CAN_TX = 15;   // 4.3B and 5B
static const int PIN_CAN_RX = 16;

// After a tap, ignore status for that circuit this long, so a status message
// sent before the relay switched doesn't flick the button back.
static const uint32_t TAP_HOLD_MS = 1500;

// A unit not heard for this long shows its circuits as No signal. Units report
// every 2 s. Also how long after start-up before unheard units count as missing.
static const uint32_t NOSIGNAL_MS = 10000;

// Backlight off after this long with no touch; the next touch wakes it.
static const uint32_t SCREEN_SLEEP_MS = 10UL * 60 * 1000;

// A timer that switched a circuit off tries again this often if it's still on.
static const uint32_t TIMER_RETRY_MS = 30000;

static tNMEA2000_twai NMEA2000(PIN_CAN_TX, PIN_CAN_RX);
static Preferences prefs;   // brightness, night mode, N2K address and Wi-Fi password, kept across restarts

static const unsigned long TransmitMessages[] = { 127502L, PGN_SETTINGS, 0 };
static const unsigned long ReceiveMessages[]  = { 127501L, PGN_SETTINGS, 0 };

// ---------- switch units heard on the bus ----------

static const int MAX_UNITS = 16;
static const int MAX_CH = 28;

struct Unit {
    bool used;
    uint8_t id, addr;
    uint32_t lastSeen;           // last 127501, 0 = never
    bool known;                  // a status has been received
    uint32_t avail, on, fault;   // bit 0 = channel 1
    bool settingsKnown;
    uint8_t sense;
    bool jumper;
    uint32_t lastAsk;
    uint32_t onSince[MAX_CH];    // when each channel came on, for timers (0 = off)
    struct Src { uint8_t addr; uint32_t first, last; } src[2];   // the last two addresses heard from
    uint32_t dupUntil;           // two devices are using this ID: don't trust its reports till then
};
static Unit units[MAX_UNITS];

static Unit *unit_get(uint8_t id, bool create) {
    for (Unit &u : units) if (u.used && u.id == id) return &u;
    if (!create) return nullptr;
    for (Unit &u : units) {
        if (!u.used) {
            memset(&u, 0, sizeof(u));
            u.used = true;
            u.id = id;
            return &u;
        }
    }
    return nullptr;
}

static bool unit_live(const Unit *u) {
    return u && u->lastSeen && millis() - u->lastSeen < NOSIGNAL_MS;
}

static bool unit_dup(const Unit *u) {
    return u && u->dupUntil && (int32_t)(u->dupUntil - millis()) > 0;
}

// Two devices reporting the same unit ID (two units on the same jumpers, say). A unit
// that changes address stops sending from the old one; two units keep alternating.
static bool note_source(Unit *u, uint8_t addr, uint32_t now) {
    Unit::Src *s = u->src;
    int k = (s[0].last && s[0].addr == addr) ? 0 : (s[1].last && s[1].addr == addr) ? 1 : -1;
    if (k < 0) {
        k = (s[0].last == 0 || (s[1].last && (int32_t)(s[0].last - s[1].last) < 0)) ? 0 : 1;
        s[k] = { addr, now | 1, now | 1 };
    } else {
        s[k].last = now | 1;
    }
    const Unit::Src &a = s[k], &b = s[1 - k];
    if (!b.last || now - b.last > 5000) return false;
    // Whichever started first was heard again after the other started: both are sending
    const Unit::Src &older = (int32_t)(a.first - b.first) < 0 ? a : b;
    const Unit::Src &newer = &older == &a ? b : a;
    return (int32_t)(older.last - newer.first) > 0;
}

static int highest_channel(uint32_t mask) { return mask ? 32 - __builtin_clz(mask) : 0; }

// ---------- circuits on the screen ----------

static uint32_t tappedAt[MAX_CIRCUITS];

static CircuitState circuit_state(int i) {
    const CircuitCfg &c = cfg.c[i];
    const Unit *u = unit_get(c.unit, false);
    uint32_t bit = 1u << (c.ch - 1);
    static bool started = false;   // a flag, not millis() < NOSIGNAL_MS, which comes round again after 49 days
    if (!started && millis() >= NOSIGNAL_MS) started = true;
    if (unit_dup(u)) return CS_DUPLICATE;
    if (!unit_live(u) || !(u->avail & bit)) {
        // Just started: give the units a moment before calling them missing
        return started ? CS_NOSIGNAL : CS_OFF;
    }
    if (u->fault & bit) return CS_FAULT;
    return (u->on & bit) ? CS_ON : CS_OFF;
}

// A circuit that faulted keeps its FAULT tag after it's switched off, until it next
// comes on with its output live.
static bool faultLatched[MAX_CIRCUITS];

static CircuitState shown_state(int i) {
    CircuitState s = circuit_state(i);
    if (s == CS_FAULT) faultLatched[i] = true;
    if (s == CS_ON) faultLatched[i] = false;
    return (s == CS_OFF && faultLatched[i]) ? CS_OFF_FAULT : s;
}

static void refresh_states() {
    uint32_t now = millis();
    for (int i = 0; i < cfg.n; i++) {
        CircuitState s = shown_state(i);
        if (tappedAt[i] && now - tappedAt[i] < TAP_HOLD_MS) continue;
        tappedAt[i] = 0;
        ui_set_state(i, s);
    }
}

static bool send_switch(uint8_t unit, uint8_t ch, bool on) {
    if (unit_dup(unit_get(unit, false))) {
        Serial.printf("Unit %u: two devices have this ID, not switching ch %u\n", unit, ch);
        return false;
    }
    tN2kBinaryStatus cmd;
    N2kResetBinaryStatus(cmd);   // every channel "unavailable" = leave alone
    N2kSetStatusBinaryOnStatus(cmd, on ? N2kOnOff_On : N2kOnOff_Off, ch);
    tN2kMsg msg;
    SetN2kPGN127502(msg, unit, cmd);
    return NMEA2000.SendMsg(msg);
}

static void cancel_pending(uint8_t unit, uint8_t ch);

void on_switch(int circuit, bool on) {
    const CircuitCfg &c = cfg.c[circuit];
    cancel_pending(c.unit, c.ch);   // a tap overrides a rule still being retried
    bool sent = send_switch(c.unit, c.ch, on);
    tappedAt[circuit] = millis() | 1;
    // Show the tap at once (a faulted circuit switched off goes to Off, keeping its tag).
    // If the command is lost, the next refresh after TAP_HOLD_MS puts it right.
    ui_set_state(circuit, on ? CS_ON : (faultLatched[circuit] ? CS_OFF_FAULT : CS_OFF));
    Serial.printf("Unit %u ch %u (%s): %s%s\n", c.unit, c.ch, c.name, on ? "ON" : "OFF",
                  sent ? "" : "  [not sent, CAN down]");
}

// ---------- rules ----------

// Rule commands are checked against what the unit then reports, and sent again if it
// hasn't switched: up to 4 tries, 2 s apart. (Taps aren't: the button shows the truth.)
struct Pending { bool used; uint8_t unit, ch; bool on; uint8_t tries; uint32_t at; };
static Pending pending[16];

static void cancel_pending(uint8_t unit, uint8_t ch) {
    for (Pending &p : pending) if (p.used && p.unit == unit && p.ch == ch) p.used = false;
}

static void want_switch(uint8_t unit, uint8_t ch, bool on) {
    cancel_pending(unit, ch);
    for (Pending &p : pending) {
        if (p.used) continue;
        p = { true, unit, ch, on, 1, millis() };
        break;
    }
    send_switch(unit, ch, on);
}

static void check_pending() {
    uint32_t now = millis();
    for (Pending &p : pending) {
        if (!p.used) continue;
        const Unit *u = unit_get(p.unit, false);
        uint32_t bit = 1u << (p.ch - 1);
        if (unit_live(u) && u->known && !unit_dup(u) && (bool)((u->on | u->fault) & bit) == p.on) {
            p.used = false;   // done
        } else if (now - p.at >= 2000) {
            if (p.tries >= 4) {
                Serial.printf("Rule: unit %u ch %u still not %s after 4 tries, giving up\n", p.unit, p.ch, p.on ? "on" : "off");
                p.used = false;
            } else {
                p.tries++;
                p.at = now;
                Serial.printf("Rule: unit %u ch %u not %s yet, sending again\n", p.unit, p.ch, p.on ? "on" : "off");
                send_switch(p.unit, p.ch, p.on);
            }
        }
    }
}

static void rule_switch(const char *why, const char *from, CircuitRef r, bool on) {
    int i = config_find(ref_unit(r), ref_ch(r));
    Serial.printf("Rule (%s %s): unit %u ch %u%s%s %s\n", from, why, ref_unit(r), ref_ch(r),
                  i >= 0 ? " " : "", i >= 0 ? cfg.c[i].name : "", on ? "ON" : "OFF");
    want_switch(ref_unit(r), ref_ch(r), on);
}

// A circuit came on or went off (as reported by its unit; Fault counts as on)
static void apply_rules(int i, bool on) {
    const CircuitCfg &c = cfg.c[i];
    if (on) for (int j = 0; j < c.n_off; j++) rule_switch("came on", c.name, c.off[j], false);
    for (int j = 0; j < c.n_with; j++) rule_switch(on ? "came on" : "went off", c.name, c.with[j], on);
}

static void check_timers() {
    uint32_t now = millis();
    for (int i = 0; i < cfg.n; i++) {
        const CircuitCfg &c = cfg.c[i];
        if (!c.timer_min) continue;
        Unit *u = unit_get(c.unit, false);
        if (!unit_live(u)) continue;
        uint32_t &since = u->onSince[c.ch - 1];
        uint32_t limit = c.timer_min * 60000UL;
        if (since && now - since >= limit) {
            Serial.printf("Timer: %s on for %u min, switching off\n", c.name, c.timer_min);
            send_switch(c.unit, c.ch, false);
            since = (now - limit + TIMER_RETRY_MS) | 1;   // try again later if it's still on
        }
    }
}

// ---------- NMEA 2000 ----------

static void on_status(const tN2kMsg &msg) {
    unsigned char instance;
    tN2kBinaryStatus status;
    if (!ParseN2kPGN127501(msg, instance, status)) return;
    Unit *u = unit_get(instance, true);
    if (!u) return;
    uint32_t now = millis();
    if (!u->lastSeen) Serial.printf("Switch unit %u found at N2K address %u\n", instance, msg.Source);
    else if (!unit_live(u)) {
        Serial.printf("Switch unit %u back\n", instance);
        u->settingsKnown = false;   // it may have restarted or been changed: ask again
    }
    if (note_source(u, msg.Source, now)) {
        if (!unit_dup(u)) Serial.printf("Switch unit %u: two devices are using this ID (addresses %u and %u)\n",
                                        instance, u->src[0].addr, u->src[1].addr);
        u->dupUntil = (now + NOSIGNAL_MS) | 1;
    }
    if (unit_dup(u)) {
        // Their reports contradict each other: show Duplicate ID, run no rules
        u->lastSeen = now;
        u->known = false;
        refresh_states();
        return;
    }

    uint32_t avail = 0, on = 0, fault = 0;
    for (int ch = 1; ch <= MAX_CH; ch++) {
        tN2kOnOff v = N2kGetStatusOnBinaryStatus(status, ch);
        if (v == N2kOnOff_Unavailable) continue;
        uint32_t bit = 1u << (ch - 1);
        avail |= bit;
        if (v == N2kOnOff_On) on |= bit;
        if (v == N2kOnOff_Error) fault |= bit;
    }

    uint32_t live = on | fault;   // fault = switched on, output dead: counts as on for rules
    if (u->known) {
        uint32_t changed = (live ^ (u->on | u->fault)) & avail & u->avail;
        for (int ch = 1; ch <= MAX_CH; ch++) {
            uint32_t bit = 1u << (ch - 1);
            if (fault & bit & ~u->fault) {
                int i = config_find(instance, ch);
                Serial.printf("Unit %u ch %u%s%s: FAULT reported\n", instance, ch, i >= 0 ? " " : "", i >= 0 ? cfg.c[i].name : "");
            }
            if (!(changed & bit)) continue;
            bool nowOn = live & bit;
            u->onSince[ch - 1] = nowOn ? (now | 1) : 0;
            int i = config_find(instance, ch);
            if (i >= 0) apply_rules(i, nowOn);
        }
    } else {
        for (int ch = 1; ch <= MAX_CH; ch++) u->onSince[ch - 1] = (live & (1u << (ch - 1))) ? (now | 1) : 0;
    }

    u->addr = msg.Source;
    u->lastSeen = now;
    u->known = true;
    u->avail = avail;
    u->on = on;
    u->fault = fault;
    refresh_states();
}

static void send_settings_msg(uint8_t dest, uint8_t type, uint8_t instance, uint8_t value) {
    tN2kMsg msg;
    msg.SetPGN(PGN_SETTINGS);
    msg.Priority = 6;
    msg.Destination = dest;
    msg.Add2ByteUInt(SETTINGS_PREFIX);
    msg.AddByte(type);
    msg.AddByte(instance);
    msg.AddByte(value);
    msg.AddByte(0xFF);
    msg.AddByte(0xFF);
    msg.AddByte(0xFF);
    NMEA2000.SendMsg(msg);
}

static void on_settings(const tN2kMsg &msg) {
    int i = 0;
    if (msg.DataLen < 6 || msg.Get2ByteUInt(i) != SETTINGS_PREFIX) return;
    if (msg.GetByte(i) != SETTINGS_REPORT) return;
    uint8_t instance = msg.GetByte(i);
    Unit *u = unit_get(instance, true);
    if (!u) return;
    u->addr = msg.Source;
    u->sense = msg.GetByte(i);
    u->jumper = msg.GetByte(i) & 1;
    if (!u->settingsKnown) Serial.printf("Switch unit %u: sensing %02X%s\n", instance, u->sense, u->jumper ? ", sense-off jumper fitted" : "");
    u->settingsKnown = true;
}

static void on_message(const tN2kMsg &msg) {
    if (msg.PGN == 127501L) on_status(msg);
    else if (msg.PGN == PGN_SETTINGS) on_settings(msg);
}

// Ask units we've heard, but whose settings we don't know, for them
static void ask_settings() {
    uint32_t now = millis();
    for (Unit &u : units) {
        if (!u.used || u.settingsKnown || !unit_live(&u) || now - u.lastAsk < 5000) continue;
        u.lastAsk = now;
        send_settings_msg(u.addr, GET_SETTINGS, u.id, 0xFF);
    }
}

static void n2k_begin() {
    uint32_t unique = (uint32_t)(ESP.getEfuseMac() & 0x1FFFFF);
    char serial[16];
    snprintf(serial, sizeof(serial), "%06lX", (unsigned long)unique);

    NMEA2000.SetN2kCANSendFrameBufSize(150);
    NMEA2000.SetN2kCANReceiveFrameBufSize(150);
    NMEA2000.SetProductInformation(serial, 1002, "Switch Panel", "0.3.0", "ESP32-S3-Touch-LCD", 1);
    // Class 120 Display, function 130 Display; 2046 = no registered manufacturer
    NMEA2000.SetDeviceInformation(unique, 130, 120, 2046);
    NMEA2000.SetMode(tNMEA2000::N2km_ListenAndNode, prefs.getUChar("addr", 30));
    NMEA2000.EnableForward(false);
    NMEA2000.ExtendTransmitMessages(TransmitMessages);
    NMEA2000.ExtendReceiveMessages(ReceiveMessages);
    NMEA2000.SetMsgHandler(on_message);
    if (!NMEA2000.Open()) Serial.println("NMEA 2000 open failed");
}

// ---------- the setup panel and page ----------

bool on_setup_open() { return web_start(); }
void on_setup_close() { web_stop(); }
const char *setup_ssid() { return web_ssid(); }
const char *setup_password() { return web_password(); }
const char *setup_url() { return web_url(); }

void units_summary(char *buf, size_t len) {
    int n = snprintf(buf, len, "Switch units heard:");
    int found = 0;
    for (const Unit &u : units) {
        if (!u.used || !u.lastSeen || n >= (int)len) continue;
        found++;
        uint32_t age = (millis() - u.lastSeen) / 1000;
        n += snprintf(buf + n, len - n, "\nUnit %u: %d channels, ", u.id, highest_channel(u.avail));
        if (n >= (int)len) break;
        if (unit_dup(&u)) n += snprintf(buf + n, len - n, "DUPLICATE ID: two devices (addresses %u and %u)", u.src[0].addr, u.src[1].addr);
        else if (unit_live(&u)) n += snprintf(buf + n, len - n, "OK%s", u.jumper ? ", sense-off jumper fitted" : "");
        else n += snprintf(buf + n, len - n, "not heard for %lu s", (unsigned long)age);
    }
    if (!found) snprintf(buf, len, "No switch units heard yet. Check the NMEA 2000 cables.");
}

void panel_state_json(String &out) {
    JsonDocument d;
    config_to_json(cfg, d["config"].to<JsonObject>());
    JsonArray arr = d["units"].to<JsonArray>();
    uint32_t now = millis();
    for (const Unit &u : units) {
        if (!u.used) continue;
        JsonObject o = arr.add<JsonObject>();
        o["id"] = u.id;
        o["addr"] = u.addr;
        o["age"] = u.lastSeen ? (now - u.lastSeen) / 1000.0 : 9999;
        JsonArray ch = o["ch"].to<JsonArray>();
        for (int c = 1; c <= highest_channel(u.avail); c++) {
            uint32_t bit = 1u << (c - 1);
            ch.add(!(u.avail & bit) ? "-" : (u.fault & bit) ? "fault" : (u.on & bit) ? "on" : "off");
        }
        if (u.settingsKnown) o["sense"] = u.sense;
        else o["sense"] = nullptr;
        o["jumper"] = u.jumper;
        o["duplicate"] = unit_dup(&u);
    }
    serializeJson(d, out);
}

bool panel_apply_config(const String &json, char *err, size_t errlen) {
    if (!config_from_json(json.c_str(), json.length(), cfg, err, errlen)) return false;
    if (!config_save()) { snprintf(err, errlen, "Couldn't save to the screen's memory"); return false; }
    Serial.printf("Layout saved: %u circuits in %u groups\n", cfg.n, cfg.n_groups);
    memset(tappedAt, 0, sizeof(tappedAt));
    memset(faultLatched, 0, sizeof(faultLatched));
    ui_rebuild();
    refresh_states();
    return true;
}

bool panel_set_sensing(int unit, int mask, char *err, size_t errlen) {
    Unit *u = (unit >= 0 && unit <= 252) ? unit_get(unit, false) : nullptr;
    if (!unit_live(u)) { snprintf(err, errlen, "Switch unit %d isn't on the bus", unit); return false; }
    if (mask < 0 || mask > 255) { snprintf(err, errlen, "Bad sensing value"); return false; }
    send_settings_msg(u->addr, SET_SENSING, u->id, mask);
    // Not shown as changed until the unit reports it back; ask again if that's lost
    u->settingsKnown = false;
    u->lastAsk = millis();
    Serial.printf("Sensing for unit %d set to %02X\n", unit, mask);
    return true;
}

// ---------- settings ----------

void on_settings_changed(int brightness, bool night) {
    prefs.putInt("brightness", brightness);
    prefs.putBool("night", night);
    Serial.printf("Settings saved: brightness %d%%, night mode %s\n", brightness, night ? "on" : "off");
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
    prefs.begin("panel", false);
    config_load();
    board_init();
    ui_create(prefs.getInt("brightness", 100), prefs.getBool("night", false));
    web_init(prefs);
    n2k_begin();
    Serial.println("Switch panel ready");
    start_watchdog();
}

void loop() {
    // Each call reads at most 20 frames; drawing can take a while, so catch up
    for (int k = 0; k < 4; k++) NMEA2000.ParseMessages();
    NMEA2000.checkBus();
    if (NMEA2000.ReadResetAddressChanged()) {
        prefs.putUChar("addr", NMEA2000.GetN2kSource());
        Serial.printf("N2K address now %u\n", NMEA2000.GetN2kSource());
    }

    static uint32_t lastTick = 0;
    if (millis() - lastTick >= 500) {
        lastTick = millis();
        refresh_states();   // catches units going quiet
        check_timers();
        check_pending();
        ask_settings();
    }

    if (web_loop()) {
        Serial.println("Setup page idle for 15 minutes");
        ui_close_setup();
    }

    board_check_sleep(SCREEN_SLEEP_MS);
    lv_timer_handler();
    delay(5);
}
