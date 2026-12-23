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
#include "sun.h"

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
static const unsigned long ReceiveMessages[]  = { 127501L, PGN_SETTINGS, 127505L, 126992L, 129025L, 129029L, 0 };

// ---------- switch units heard on the bus ----------

// A time to measure from later, where 0 means "not set". Never in the future: a stamp even
// 1 ms ahead makes "how long ago" come out as 49 days.
static uint32_t stamp(uint32_t t) { return t ? t : 0xFFFFFFFF; }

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
    uint32_t sawOn;              // channels seen coming on (else already on when first heard, so onSince is a guess)
    struct Src { uint8_t addr; uint32_t first, last; } src[2];   // the last two addresses heard from
    uint32_t dupUntil;           // two devices are using this ID: don't trust its reports till then
    uint8_t reason[8];           // fault reason per channel (FR_*), from the unit's fault report
    uint32_t reasonAt;           // when that report was heard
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

// The unit is heard but its relay board isn't answering, so it can't say what's on
static bool board_lost(const Unit *u, int ch) {
    return u && ch <= 8 && !(u->avail & (1u << (ch - 1))) && u->reason[ch - 1] == FR_RELAY_BOARD;
}

// The channels the unit has, whether or not it can say what they're doing
static uint32_t unit_channels(const Unit *u) {
    uint32_t m = u->avail;
    for (int ch = 1; ch <= 8; ch++) if (board_lost(u, ch)) m |= 1u << (ch - 1);
    return m;
}

// Units repeat their fault report every 2 s while there's anything in it. If the report
// that says all is well gets lost, forget the old one, so "Bypassed" can't stick.
static const uint32_t REASON_STALE_MS = 10000;
static void forget_old_reasons() {
    for (Unit &u : units)
        if (u.used && u.reasonAt && millis() - u.reasonAt > REASON_STALE_MS) {
            memset(u.reason, 0, sizeof(u.reason));
            u.reasonAt = 0;
        }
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
        s[k] = { addr, stamp(now), stamp(now) };
    } else {
        s[k].last = stamp(now);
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
    if (unit_live(u) && board_lost(u, c.ch)) return CS_FAULT;
    // Just started: give the units a moment before calling them missing
    if (!unit_live(u)) return started ? CS_NOSIGNAL : CS_OFF;
    if (!(u->avail & bit)) return started ? CS_NOCHANNEL : CS_OFF;
    if (u->fault & bit) return CS_FAULT;
    if ((u->on & bit) && c.ch <= 8 && u->reason[c.ch - 1] == FR_BYPASS) return CS_BYPASS;
    return (u->on & bit) ? CS_ON : CS_OFF;
}

// A circuit that faulted keeps its FAULT tag after it's switched off, until it next
// comes on with its output live or the fault is reset from its detail card.
static bool faultLatched[MAX_CIRCUITS];
static uint8_t faultWhy[MAX_CIRCUITS];    // the last fault's reason, for the detail card
static uint32_t faultAt[MAX_CIRCUITS];    // when it was first seen
static uint32_t resetAt[MAX_CIRCUITS];    // reset while still on: forget the fault once it's off
static const uint32_t RESET_WAIT_MS = 10000;

static uint8_t unit_reason(const CircuitCfg &c) {
    const Unit *u = unit_get(c.unit, false);
    return (u && c.ch <= 8) ? u->reason[c.ch - 1] : FR_NONE;
}

static CircuitState shown_state(int i) {
    CircuitState s = circuit_state(i);
    if (s == CS_FAULT) {
        if (!faultLatched[i]) { faultAt[i] = millis() ? millis() : 1; faultWhy[i] = FR_NONE; }
        faultLatched[i] = true;
        uint8_t r = unit_reason(cfg.c[i]);
        if (r != FR_NONE) faultWhy[i] = r;
    }
    if (resetAt[i] && millis() - resetAt[i] > RESET_WAIT_MS) resetAt[i] = 0;   // it never went off
    if (s == CS_ON || (s == CS_OFF && resetAt[i])) { faultLatched[i] = false; resetAt[i] = 0; }
    return (s == CS_OFF && faultLatched[i]) ? CS_OFF_FAULT : s;
}

static void update_alert();

static void refresh_states() {
    uint32_t now = millis();
    forget_old_reasons();
    update_alert();
    for (int i = 0; i < cfg.n; i++) {
        CircuitState s = shown_state(i);
        if (tappedAt[i] && now - tappedAt[i] < TAP_HOLD_MS) continue;
        tappedAt[i] = 0;
        ui_set_state(i, s);
    }
}

static bool send_switch(uint8_t unit, uint8_t ch, bool on) {
    if (unit_dup(unit_get(unit, false))) {
        Log.printf("Unit %u: two devices have this ID, not switching ch %u\n", unit, ch);
        return false;
    }
    tN2kBinaryStatus cmd;
    N2kResetBinaryStatus(cmd);   // every channel "unavailable" = leave alone
    N2kSetStatusBinaryOnStatus(cmd, on ? N2kOnOff_On : N2kOnOff_Off, ch);
    tN2kMsg msg;
    SetN2kPGN127502(msg, unit, cmd);
    return NMEA2000.SendMsg(msg);
}

static bool want_switch(uint8_t unit, uint8_t ch, bool on, bool tap);

void on_switch(int circuit, bool on) {
    const CircuitCfg &c = cfg.c[circuit];
    bool sent = want_switch(c.unit, c.ch, on, true);   // overrides a rule still being retried
    tappedAt[circuit] = millis() ? millis() : 1;
    // Show the tap at once (a faulted circuit switched off goes to Off, keeping its tag).
    // If every try is lost, the next refresh after TAP_HOLD_MS puts it right.
    ui_set_state(circuit, on ? CS_ON : (faultLatched[circuit] ? CS_OFF_FAULT : CS_OFF));
    Log.printf("Unit %u ch %u (%s): %s%s\n", c.unit, c.ch, c.name, on ? "ON" : "OFF",
                  sent ? "" : "  [not sent, CAN down]");
}

// A fault that's still there can't just be hidden: the circuit is switched off, and the
// fault is forgotten once the unit reports it off.
FaultReset fault_reset_kind(int circuit) {
    CircuitState s = shown_state(circuit);
    return s == CS_FAULT ? FAULT_SWITCH_OFF : s == CS_OFF_FAULT ? FAULT_CLEAR : FAULT_NONE;
}

void fault_reset(int circuit) {
    FaultReset k = fault_reset_kind(circuit);
    if (k == FAULT_NONE) return;
    Log.printf("%s: fault reset\n", cfg.c[circuit].name);
    if (k == FAULT_SWITCH_OFF) {
        resetAt[circuit] = stamp(millis());
        on_switch(circuit, false);
    } else {
        faultLatched[circuit] = false;
        ui_set_state(circuit, shown_state(circuit));
    }
}

// ---------- rules ----------

// Commands are checked against what the unit then reports, and sent again if it hasn't
// switched. Rules: up to 4 tries, 2 s apart. Taps: up to 3, all within TAP_HOLD_MS, so
// nothing switches after the button has gone back to what the unit reports.
struct Pending { bool used, tap; uint8_t unit, ch; bool on; uint8_t tries; uint32_t at, first; };
static Pending pending[16];
static const uint32_t TAP_RETRY_MS = 400, RULE_RETRY_MS = 2000;

static void cancel_pending(uint8_t unit, uint8_t ch) {
    for (Pending &p : pending) if (p.used && p.unit == unit && p.ch == ch) p.used = false;
}

static bool want_switch(uint8_t unit, uint8_t ch, bool on, bool tap) {
    cancel_pending(unit, ch);
    for (Pending &p : pending) {
        if (p.used) continue;
        p = { true, tap, unit, ch, on, 1, millis(), millis() };
        break;
    }
    return send_switch(unit, ch, on);
}

static void check_pending() {
    uint32_t now = millis();
    for (Pending &p : pending) {
        if (!p.used) continue;
        const Unit *u = unit_get(p.unit, false);
        uint32_t bit = 1u << (p.ch - 1);
        const char *who = p.tap ? "Tap" : "Rule";
        // Only a report heard since the command counts: an older one may be out of date
        bool heard = unit_live(u) && (int32_t)(u->lastSeen - p.at) > 0;
        if (heard && u->known && !unit_dup(u) && (u->avail & bit) && (bool)((u->on | u->fault) & bit) == p.on) {
            p.used = false;   // done
        } else if (now - p.at >= (p.tap ? TAP_RETRY_MS : RULE_RETRY_MS)) {
            if (p.tries >= (p.tap ? 3 : 4) || (p.tap && now - p.first >= TAP_HOLD_MS)) {
                Log.printf("%s: unit %u ch %u still not %s after %u tries, giving up\n", who, p.unit, p.ch, p.on ? "on" : "off", p.tries);
                p.used = false;
            } else {
                p.tries++;
                p.at = now;
                Log.printf("%s: unit %u ch %u not %s yet, sending again\n", who, p.unit, p.ch, p.on ? "on" : "off");
                send_switch(p.unit, p.ch, p.on);
            }
        }
    }
}

static void rule_switch(const char *why, const char *from, CircuitRef r, bool on) {
    int i = config_find(ref_unit(r), ref_ch(r));
    Log.printf("Rule (%s %s): unit %u ch %u%s%s %s\n", from, why, ref_unit(r), ref_ch(r),
                  i >= 0 ? " " : "", i >= 0 ? cfg.c[i].name : "", on ? "ON" : "OFF");
    want_switch(ref_unit(r), ref_ch(r), on, false);
}

// ---------- channel test (setup page) ----------
//
// Switches a channel on for 3 seconds, to see what's wired to it. Its rules don't run.
static struct { bool used, ending; uint8_t unit, ch; uint32_t at; } chTest;
static const uint32_t TEST_ON_MS = 3000, TEST_END_MS = 10000;

static bool under_test(uint8_t unit, uint8_t ch) { return chTest.used && chTest.unit == unit && chTest.ch == ch; }

bool panel_test_channel(int unit, int ch, char *err, size_t errlen) {
    const Unit *u = unit >= 0 && unit <= 252 ? unit_get(unit, false) : nullptr;
    if (!u || !unit_live(u) || !u->known) { snprintf(err, errlen, "Unit %d isn't being heard", unit); return false; }
    if (unit_dup(u)) { snprintf(err, errlen, "Two units have ID %d", unit); return false; }
    if (ch < 1 || ch > MAX_CH || !(u->avail & (1u << (ch - 1)))) { snprintf(err, errlen, "Unit %d has no channel %d", unit, ch); return false; }
    int i = config_find(unit, ch);
    if (i >= 0 && cfg.c[i].confirm) { snprintf(err, errlen, "%s asks before switching, so it can't be tested", cfg.c[i].name); return false; }
    if ((u->on | u->fault) & (1u << (ch - 1))) { snprintf(err, errlen, "It's already on"); return false; }
    if (chTest.used) { snprintf(err, errlen, "Another test is still running"); return false; }
    chTest = { true, false, (uint8_t)unit, (uint8_t)ch, millis() };
    Log.printf("Test: unit %d ch %d on for 3 s\n", unit, ch);
    cancel_pending(unit, ch);
    if (send_switch(unit, ch, true)) return true;
    chTest.used = false;
    snprintf(err, errlen, "Couldn't send on NMEA 2000");
    return false;
}

static void check_test() {
    if (!chTest.used) return;
    uint32_t t = millis() - chTest.at;
    if (!chTest.ending && t >= TEST_ON_MS) {
        chTest.ending = true;
        want_switch(chTest.unit, chTest.ch, false, false);   // sent again if it doesn't go off
    } else if (chTest.ending && t >= TEST_END_MS) {
        chTest.used = false;
    }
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
            Log.printf("Timer: %s on for %u min, switching off\n", c.name, c.timer_min);
            send_switch(c.unit, c.ch, false);
            since = stamp(now - limit + TIMER_RETRY_MS);   // try again later if it's still on
        }
    }
}

static bool testMode = false;   // made-up battery, tanks and history; the switch stays on across restarts

// ---------- off after sunrise ----------
//
// A circuit set up for it (the anchor light) switches off 30 minutes after sunrise,
// unless that's unticked on its card. It's switched on by hand. Sunrise comes from the
// clock and the boat's last position, both kept through a power cut, so it works with the
// instruments off. It switches off once a morning: turned back on after that, it stays on
// until the next. If the screen or the switch unit had no power at the time, it catches up
// when they're back, as long as it's before sunset.

static float boatLat = NAN, boatLon = NAN;

// Some GPS units send 0, 0 until they have a fix. Sunrise there could be hours out.
static bool no_fix(double lat, double lon) { return fabs(lat) < 0.01 && fabs(lon) < 0.01; }

static void save_position(double lat, double lon, const char *from) {
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180 || no_fix(lat, lon)) return;
    bool first = isnan(boatLat);
    // Kept in flash when it moves about 3 miles, so a passage doesn't wear the flash out
    if (first || fabsf(boatLat - lat) > 0.05f || fabsf(boatLon - lon) > 0.05f / cosf(lat * M_PI / 180)) {
        prefs.putFloat("lat", lat);
        prefs.putFloat("lon", lon);
        if (first) Log.printf("Position from %s: %.3f, %.3f\n", from, lat, lon);
    }
    boatLat = lat; boatLon = lon;
}

static void on_position(const tN2kMsg &msg) {
    double lat, lon;
    if (msg.PGN == 129025L) {
        if (!ParseN2kPGN129025(msg, lat, lon)) return;
    } else {
        unsigned char sid; uint16_t days; double secs, alt; tN2kGNSStype gt; tN2kGNSSmethod gm;
        unsigned char nsat; double hdop, pdop, geo; unsigned char nref; tN2kGNSStype rt; uint16_t rid; double age;
        if (!ParseN2kPGN129029(msg, sid, days, secs, lat, lon, alt, gt, gm, nsat, hdop, pdop, geo, nref, rt, rid, age)) return;
        if (gm == N2kGNSSm_noGNSS) return;
    }
    if (N2kIsNA(lat) || N2kIsNA(lon)) return;
    save_position(lat, lon, "NMEA 2000");
}

static const uint32_t AFTER_SUNRISE = 30 * 60;
static const uint32_t SUN_WARN_MS = 15000;   // after start-up, time for the instruments to send the time and position
// untick: the card's box is unticked. done: the last switch-off time dealt with (UTC seconds)
struct SunSaved { uint16_t ref; uint8_t untick, spare; uint32_t done; };
static SunSaved sun[MAX_CIRCUITS];

static void sun_save() { prefs.putBytes("sunoff", sun, sizeof(sun)); }

static SunSaved *sun_find(int circuit) {
    uint16_t ref = make_ref(cfg.c[circuit].unit, cfg.c[circuit].ch);
    for (SunSaved &t : sun) if (t.ref == ref) return &t;
    for (SunSaved &t : sun) {
        if (t.ref) continue;
        t = { ref, 0, 0, hist_now() };   // a sunrise already past doesn't count
        sun_save();
        return &t;
    }
    return nullptr;
}

// The switch-off time in the morning of UTC day d, and the sunset that follows it
static bool sun_off_at(uint32_t d, uint32_t &off, uint32_t &sunset) {
    uint32_t r, s, r2;
    if (!sun_rise_set(d, boatLat, boatLon, r, s)) return false;
    off = r + AFTER_SUNRISE;
    if (s < r && !sun_rise_set(d + 1, boatLat, boatLon, r2, s)) return false;
    sunset = s;
    return true;
}

bool sun_off_get(int circuit, SunOff &v) {
    if (circuit < 0 || circuit >= cfg.n || !cfg.c[circuit].sun_off) return false;
    const SunSaved *t = sun_find(circuit);
    v.ticked = t && !t->untick;
    v.next = 0;
    uint32_t now = hist_now(), off, sunset;
    if (!now || isnan(boatLat)) return true;
    for (uint32_t d = now / 86400 - 1; d <= now / 86400 + 2 && !v.next; d++)
        if (sun_off_at(d, off, sunset) && off > now) v.next = off;
    return true;
}

// When a circuit that's on will go off after sunrise: by its own setting, or because it
// follows one that will. 0 if it won't.
uint32_t sun_goes_off(int circuit) {
    if (circuit < 0 || circuit >= cfg.n) return 0;
    uint32_t seen = 1u << circuit, best = 0;   // the circuit, then those it follows, and so on
    uint8_t queue[MAX_CIRCUITS] = { (uint8_t)circuit };
    for (int head = 0, tail = 1; head < tail; head++) {
        int i = queue[head];
        SunOff v;
        if (sun_off_get(i, v) && v.ticked && v.next && (!best || v.next < best)) best = v.next;
        CircuitRef ref = make_ref(cfg.c[i].unit, cfg.c[i].ch);
        for (int l = 0; l < cfg.n; l++) {
            const CircuitCfg &c = cfg.c[l];
            if (seen & (1u << l)) continue;
            bool leads = false;
            for (int j = 0; j < c.n_with; j++) leads |= c.with[j] == ref;
            const Unit *u = leads ? unit_get(c.unit, false) : nullptr;
            if (!u || !((u->on | u->fault) & (1u << (c.ch - 1)))) continue;   // only one that's on can go off
            seen |= 1u << l;
            queue[tail++] = l;
        }
    }
    return best;
}

void sun_off_set(int circuit, bool ticked) {
    SunSaved *t = sun_find(circuit);
    if (!t) return;
    t->untick = !ticked;
    t->done = hist_now();   // a sunrise already past doesn't count
    sun_save();
    Log.printf("%s: off after sunrise %s\n", cfg.c[circuit].name, ticked ? "ticked" : "unticked");
}

// What's stopping the sunrise switch-off from working, if any circuit has it ticked
static const char *sun_blocked() {
    bool noTime = !hist_now();
    if ((!noTime && !isnan(boatLat)) || millis() < SUN_WARN_MS) return nullptr;
    for (int i = 0; i < cfg.n; i++) {
        SunOff v;
        if (sun_off_get(i, v) && v.ticked) return noTime ? "Time not set" : "No position";
    }
    return nullptr;
}

static void check_sun_off() {
    uint32_t now = hist_now();
    for (SunSaved &t : sun) {   // forget circuits no longer set up for this
        int i = t.ref ? config_find(ref_unit(t.ref), ref_ch(t.ref)) : -1;
        if (t.ref && (i < 0 || !cfg.c[i].sun_off)) { t = {}; sun_save(); }
    }
    if (!now || isnan(boatLat)) return;
    for (int i = 0; i < cfg.n; i++) {
        const CircuitCfg &c = cfg.c[i];
        if (!c.sun_off) continue;
        SunSaved *t = sun_find(i);
        if (!t || t->untick) continue;
        const Unit *u = unit_get(c.unit, false);
        if (!unit_live(u) || !u->known || unit_dup(u) || !(u->avail & (1u << (c.ch - 1)))) continue;   // wait till it can be switched
        for (uint32_t d = now / 86400 - 1; d <= now / 86400; d++) {
            uint32_t off, sunset;
            if (!sun_off_at(d, off, sunset) || now < off || now >= sunset || t->done >= off) continue;
            t->done = off;
            sun_save();
            uint32_t bit = 1u << (c.ch - 1);
            if (!((u->on | u->fault) & bit)) continue;
            // Turned on by hand since then (the time wasn't known until now): leave it on
            if ((u->sawOn & bit) && now - (millis() - u->onSince[c.ch - 1]) / 1000 >= off) continue;
            Log.printf("30 minutes after sunrise: %s off\n", c.name);
            want_switch(c.unit, c.ch, false, false);
        }
    }
}

static void sun_begin() {
    if (prefs.isKey("lat")) { boatLat = prefs.getFloat("lat", NAN); boatLon = prefs.getFloat("lon", NAN); }
    if (no_fix(boatLat, boatLon)) boatLat = boatLon = NAN;   // saved by older firmware
    if (prefs.getBytesLength("sunoff") == sizeof(sun)) prefs.getBytes("sunoff", sun, sizeof(sun));
    if (prefs.isKey("suntimer")) prefs.remove("suntimer");   // from the older sunset timer
}

static void sun_report() {
    if (isnan(boatLat)) { Log.println("No position yet"); return; }
    uint32_t now = hist_now();
    Log.printf("Position %.3f, %.3f\n", boatLat, boatLon);
    if (!now) { Log.println("Time not known yet"); return; }
    uint32_t r, s;
    char a[8], b[8];
    auto hm = [](uint32_t e, char *out) { time_t t = e; struct tm l; localtime_r(&t, &l); strftime(out, 8, "%H:%M", &l); };
    if (sun_rise_set(now / 86400, boatLat, boatLon, r, s)) { hm(r, a); hm(s, b); Log.printf("Today: sunrise %s, sunset %s\n", a, b); }
    for (int i = 0; i < cfg.n; i++) {
        SunOff v;
        if (!sun_off_get(i, v)) continue;
        if (v.next) hm(v.next, b); else strcpy(b, "?");
        Log.printf("%s: off after sunrise %s, next at %s\n", cfg.c[i].name, v.ticked ? "ticked" : "unticked", b);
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
    if (!u->lastSeen) Log.printf("Switch unit %u found at N2K address %u\n", instance, msg.Source);
    else if (!unit_live(u)) {
        Log.printf("Switch unit %u back\n", instance);
        u->settingsKnown = false;   // it may have restarted or been changed: ask again
    }
    if (note_source(u, msg.Source, now)) {
        if (!unit_dup(u)) Log.printf("Switch unit %u: two devices are using this ID (addresses %u and %u)\n",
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
        // Channels whose state wasn't known until now: as when first heard, no rules
        uint32_t back = avail & ~u->avail;
        for (int ch = 1; ch <= MAX_CH; ch++) {
            uint32_t bit = 1u << (ch - 1);
            if (!(back & bit)) continue;
            uint32_t &since = u->onSince[ch - 1];
            if (!(live & bit)) since = 0;
            else if (!since) since = stamp(now);
            u->sawOn &= ~bit;
        }
        uint32_t changed = (live ^ (u->on | u->fault)) & avail & u->avail;
        for (int ch = 1; ch <= MAX_CH; ch++) {
            uint32_t bit = 1u << (ch - 1);
            if (fault & bit & ~u->fault) {
                int i = config_find(instance, ch);
                Log.printf("Unit %u ch %u%s%s: FAULT reported\n", instance, ch, i >= 0 ? " " : "", i >= 0 ? cfg.c[i].name : "");
            }
            if (!(changed & bit)) continue;
            bool nowOn = live & bit;
            u->onSince[ch - 1] = nowOn ? stamp(now) : 0;
            if (nowOn) u->sawOn |= bit; else u->sawOn &= ~bit;
            int i = config_find(instance, ch);
            if (under_test(instance, ch)) {
                if (!nowOn) chTest.used = false;   // it's off again: finished
            } else if (i >= 0) apply_rules(i, nowOn);
        }
    } else {
        u->sawOn = 0;
        for (int ch = 1; ch <= MAX_CH; ch++) u->onSince[ch - 1] = (live & (1u << (ch - 1))) ? stamp(now) : 0;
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
    uint8_t type = msg.GetByte(i);
    if (type == FAULT_REPORT) {
        Unit *u = unit_get(msg.GetByte(i), false);
        if (!u || unit_dup(u)) return;
        for (int k = 0; k < 4; k++) {
            uint8_t b = msg.GetByte(i);
            u->reason[2 * k] = b & 0x0F;
            u->reason[2 * k + 1] = b >> 4;
        }
        u->reasonAt = stamp(millis());
        refresh_states();
        return;
    }
    if (type != SETTINGS_REPORT) return;
    uint8_t instance = msg.GetByte(i);
    Unit *u = unit_get(instance, true);
    if (!u) return;
    u->addr = msg.Source;
    u->sense = msg.GetByte(i);
    u->jumper = msg.GetByte(i) & 1;
    if (!u->settingsKnown) Log.printf("Switch unit %u: sensing %02X%s\n", instance, u->sense, u->jumper ? ", sense-off jumper fitted" : "");
    u->settingsKnown = true;
}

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
    hist_set_time((uint32_t)days * 86400UL + (uint32_t)secs, "NMEA 2000");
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
static void ask_settings() {
    uint32_t now = millis();
    for (Unit &u : units) {
        if (!u.used || u.settingsKnown || !unit_live(&u) || now - u.lastAsk < 5000) continue;
        u.lastAsk = now;
        send_settings_msg(u.addr, GET_SETTINGS, u.id, 0xFF);
    }
}

// ---------- clock battery ----------

// Whether the clock chip's coin cell looked flat or missing when the screen was last powered
// up. Only a power-up tests the cell, so the answer is kept through other restarts.
static bool clockBattBad = false;

static void check_clock_battery() {
    clockBattBad = prefs.getBool("clkbatt", false);
    int stopped = board_rtc_stopped();
    bool bad = stopped == 1 || (clockBattBad && !(stopped == 0 && esp_reset_reason() == ESP_RST_POWERON));
    if (bad != clockBattBad) prefs.putBool("clkbatt", bad);
    clockBattBad = bad;
    if (bad) Log.println("Clock battery flat or missing");
}

// ---------- alerts and detail card ----------

// Each kind of alert has a set of problems that are on (which units, which battery alarms)
// and those dismissed. A problem that clears is forgotten, so if it happens again it's new.
enum { AL_LAYOUT, AL_DUP, AL_LOST, AL_BATTERY, AL_SUN, AL_CLOCK, AL_TEST, AL_KINDS };   // most serious first
static_assert(AL_KINDS == MAX_ALERTS, "one alert of each kind");
struct AlertSet {
    uint32_t on[8], seen[8];   // 256 bits: one for each unit ID
    uint32_t newAt;            // when a problem was last added
    bool isNew;                // within WORDS_MS of that
};
static AlertSet alertSets[AL_KINDS];
static bool bmvHeard = false;
static const uint32_t WORDS_MS = 10000;   // a new alert shows in words in the header this long

static void put_bit(uint32_t *set, uint8_t n) { set[n / 32] |= 1u << (n % 32); }

static void update_alert() {
    static bool started = false;
    if (!started && millis() >= NOSIGNAL_MS) started = true;
    uint32_t now[AL_KINDS][8] = {};
    char dup[48] = "", lost[48] = "";
    int nd = 0, nl = 0, dups = 0, losts = 0;
    uint8_t done[MAX_CIRCUITS]; int ns = 0;
    for (int i = 0; i < cfg.n; i++) {
        uint8_t id = cfg.c[i].unit;
        bool had = false;
        for (int k = 0; k < ns; k++) had |= done[k] == id;
        if (had) continue;
        done[ns++] = id;
        const Unit *u = unit_get(id, false);
        if (unit_dup(u)) {
            put_bit(now[AL_DUP], id);
            if (nd < (int)sizeof(dup)) nd += snprintf(dup + nd, sizeof(dup) - nd, "%s%u", dups++ ? ", " : "", id);
        } else if (started && !unit_live(u)) {
            put_bit(now[AL_LOST], id);
            if (nl < (int)sizeof(lost)) nl += snprintf(lost + nl, sizeof(lost) - nl, "%s%u", losts++ ? ", " : "", id);
        }
    }
    bool noUnits = true;   // none at all, used on this screen or not
    for (const Unit &u : units) if (u.used && unit_live(&u)) noUnits = false;
    now[AL_LAYOUT][0] = cfg_lost;
    now[AL_CLOCK][0] = clockBattBad;
    now[AL_TEST][0] = testMode;
    const char *sunWhy = sun_blocked();
    now[AL_SUN][0] = sunWhy != nullptr;
    BmvData bd;
    uint32_t bage;
    bmvHeard = bmv_data(bd, bage);
    now[AL_BATTERY][0] = bmvHeard ? bd.alarm : 0;

    AlertInfo list[AL_KINDS] = {};
    int n = 0;
    const char *words = "";   // the most serious new alert
    for (int k = 0; k < AL_KINDS; k++) {
        AlertSet &s = alertSets[k];
        // Out of Bluetooth range for a moment isn't the battery alarm clearing
        bool unknown = k == AL_BATTERY && !bmvHeard;
        bool any = false, unseen = false, added = false;
        for (int w = 0; w < 8; w++) {
            if (now[k][w] & ~s.on[w]) added = true;
            if (!unknown) { s.on[w] = now[k][w]; s.seen[w] &= now[k][w]; }
            any |= now[k][w] != 0;
            unseen |= (now[k][w] & ~s.seen[w]) != 0;
        }
        if (added) { s.isNew = true; s.newAt = millis(); }
        if ((!any && !unknown) || !unseen || millis() - s.newAt >= WORDS_MS) s.isNew = false;
        if (!any) continue;
        AlertInfo &a = list[n++];
        a.seen = !unseen;
        a.minor = k >= AL_SUN;   // these leave everything working, and a light left on is safe
        const char *todo = "";
        switch (k) {
        case AL_LAYOUT:
            strlcpy(a.what, "Layout lost", sizeof(a.what));
            todo = "Load your backup from the setup page.";
            break;
        case AL_DUP:
            snprintf(a.what, sizeof(a.what), dups > 1 ? "Units %s: two devices have each ID" : "Unit %s: two devices have this ID", dup);
            todo = dups > 1 ? "Give one of each pair a different ID." : "Give one of them a different ID.";
            break;
        case AL_LOST:
            if (noUnits) strlcpy(a.what, "No switch units present", sizeof(a.what));
            else snprintf(a.what, sizeof(a.what), "No signal from unit%s %s", losts > 1 ? "s" : "", lost);
            todo = noUnits || losts > 1 ? "Check their power and NMEA 2000 cables." : "Check its power and NMEA 2000 cable.";
            break;
        case AL_BATTERY: {
            int len = snprintf(a.what, sizeof(a.what), "Battery: ");
            for (int b = 0, c = 0; b < 16; b++) {
                if (!(bd.alarm & (1u << b)) || len >= (int)sizeof(a.what)) continue;
                len += snprintf(a.what + len, sizeof(a.what) - len, "%s%s", c++ ? ", " : "", bmv_alarm_name(1u << b));
            }
            todo = bd.alarm & (BMV_ALARM_LOW_V | BMV_ALARM_LOW_SOC) ? "Charge soon or switch things off." : "Set in the battery monitor.";
            break;
        }
        case AL_SUN:
            snprintf(a.what, sizeof(a.what), "%s: no sunrise switch-off", sunWhy);
            todo = hist_now() ? "Turn on the chartplotter to get it." : "Open the setup page to set it.";
            break;
        case AL_CLOCK:
            strlcpy(a.what, "Clock battery flat or missing", sizeof(a.what));
            todo = "Fit a new coin cell in the screen.";
            break;
        case AL_TEST:
            strlcpy(a.what, "Test data showing", sizeof(a.what));
            todo = "Battery and tank readings are made up.";
            break;
        }
        strlcpy(a.todo, todo, sizeof(a.todo));
        if (added && k == AL_BATTERY) board_wake();   // light the screen
        if (s.isNew && !words[0]) words = a.what;
    }
    ui_set_alerts(list, n, words);
}

void on_alerts_dismissed() {
    for (int k = 0; k < AL_KINDS; k++) {
        if (k == AL_BATTERY && !bmvHeard) continue;   // not on the list just now
        memcpy(alertSets[k].seen, alertSets[k].on, sizeof(alertSets[k].seen));
    }
    update_alert();
}

static void fmt_age(char *buf, size_t len, uint32_t ms) {
    uint32_t m = ms / 60000;
    if (m < 1)            snprintf(buf, len, "under a minute");
    else if (m < 60)      snprintf(buf, len, "%lu min", (unsigned long)m);
    else if (m < 48 * 60) snprintf(buf, len, "%lu h %lu min", (unsigned long)(m / 60), (unsigned long)(m % 60));
    else                  snprintf(buf, len, "%lu days", (unsigned long)(m / 1440));
}

// What went wrong (with how long ago) and what to check, for each fault reason (FR_*).
static const char *const WHY_TEXT[] = {
    "No power at the output, %s ago",
    "Lost power %s ago",
    "No power when switched on, %s ago",
    "Several circuits lost power %s ago",
    "Still live when switched off, %s ago",
    "Relay board stopped responding %s ago",
};
static const char *const CHECK_TEXT[] = {
    "Check the fuse, then the relay.",
    "Check the fuse, then the wiring for a short.",
    "Check the fuse, then the relay and the sense wire.",
    "Check the main fuse and the isolator.",
    "Check for a bypass fuse, a stuck relay or another feed.",
    "Check power to the switch unit, then restart it.",
};

void circuit_detail(int i, CircuitDetail &d) {
    const CircuitCfg &c = cfg.c[i];
    const Unit *u = unit_get(c.unit, false);
    uint32_t bit = 1u << (c.ch - 1);
    uint32_t now = millis();
    char age[32];
    char *buf = d.text;
    const size_t len = sizeof(d.text);
    int n = 0;
    buf[0] = 0;
    auto add = [&](const char *fmt, auto... a) { if (n < (int)len) n += snprintf(buf + n, len - n, fmt, a...); };
    auto state = [&](const char *fmt, auto... a) { snprintf(d.state, sizeof(d.state), fmt, a...); };
    snprintf(d.where, sizeof(d.where), "Unit %u, channel %u", c.unit, c.ch);

    CircuitState s = shown_state(i);
    uint8_t why = faultWhy[i] < 6 ? faultWhy[i] : 0;
    d.problem = s != CS_ON && s != CS_OFF;
    switch (s) {
        case CS_NOSIGNAL:
            if (u && u->lastSeen) { fmt_age(age, sizeof(age), now - u->lastSeen); state("No signal for %s", age); }
            else state("Unit %u not heard yet", c.unit);
            add("Check the switch unit's power and its NMEA 2000 cable.\n");
            break;
        case CS_NOCHANNEL:
            state("Unit %u has no channel %u", c.unit, c.ch);
            add("Check this circuit's channel on the setup page.\n");
            break;
        case CS_DUPLICATE:
            state("Two units have ID %u", c.unit);
            add("They're at addresses %u and %u. Give one of them a different ID.\n", u->src[0].addr, u->src[1].addr);
            break;
        case CS_FAULT:
        case CS_OFF_FAULT:
            fmt_age(age, sizeof(age), now - faultAt[i]);
            state(WHY_TEXT[why], age);
            add("%s\n", CHECK_TEXT[why]);
            break;
        case CS_BYPASS:
            state("Bypassed: still live");
            add("Switching it off from here won't cut the power.\n%s\n", CHECK_TEXT[FR_BYPASS]);
            break;
        case CS_ON:
            if (u && u->onSince[c.ch - 1]) { fmt_age(age, sizeof(age), now - u->onSince[c.ch - 1]); state("On for %s", age); }
            else state("On");
            break;
        default:
            state("Off");
    }

    if (c.timer_min && u && (s == CS_ON || s == CS_FAULT)) {
        uint32_t since = u->onSince[c.ch - 1], limit = c.timer_min * 60000UL;
        if (since && now - since < limit) {
            fmt_age(age, sizeof(age), limit - (now - since));
            add("Switches off in %s.\n", age);
        }
    }
    while (n > 0 && n <= (int)len && buf[n - 1] == '\n') buf[--n] = 0;   // no blank line at the end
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

void units_summary(char *buf, size_t len) {
    int n = snprintf(buf, len, "Switch units heard:");
    int found = 0;
    for (const Unit &u : units) {
        if (!u.used || !u.lastSeen || n >= (int)len) continue;
        found++;
        uint32_t age = (millis() - u.lastSeen) / 1000;
        n += snprintf(buf + n, len - n, "\nUnit %u: %d channels, ", u.id, highest_channel(unit_channels(&u)));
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
        for (int c = 1; c <= highest_channel(unit_channels(&u)); c++) {
            uint32_t bit = 1u << (c - 1);
            ch.add(board_lost(&u, c) ? "fault" : !(u.avail & bit) ? "-" : (u.fault & bit) ? "fault" : (u.on & bit) ? "on" : "off");
        }
        if (u.settingsKnown) o["sense"] = u.sense;
        else o["sense"] = nullptr;
        o["jumper"] = u.jumper;
        o["duplicate"] = unit_dup(&u);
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
    d["clockbatt"] = clockBattBad;
    serializeJson(d, out);
}

bool panel_apply_config(const String &json, char *err, size_t errlen) {
    static PanelCfg next;   // static: too big for the stack
    if (!config_from_json(json.c_str(), json.length(), next, err, errlen)) return false;
    if (!config_rules_ok(next, err, errlen)) return false;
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

void run_command(const char *line) {
    if (!strcmp(line, "test on")) panel_set_test(true);
    else if (!strcmp(line, "test off")) panel_set_test(false);
    else if (!strcmp(line, "memory")) print_memory("now");
    else if (!strcmp(line, "restart")) { Log.println("Restarting"); delay(200); ESP.restart(); }
    else if (!strcmp(line, "sun")) sun_report();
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
    else if (line[0]) Log.println("Commands: test on, test off, memory, restart, swipetest, pagetest, idletest, sun, position <lat> <lon>");
}

static void serial_commands() {
    static char line[32];
    static int len = 0;
    while (Serial.available()) {
        char c = Serial.read();
        if (c != '\n' && c != '\r') { if (len < (int)sizeof(line) - 1) line[len++] = c; continue; }
        line[len] = 0;
        run_command(line);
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

// ---------- settings ----------

void on_settings_changed(int brightness, bool night) {
    prefs.putInt("brightness", brightness);
    prefs.putBool("night", night);
    Log.printf("Settings saved: brightness %d%%, night mode %s\n", brightness, night ? "on" : "off");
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
    // Times on charts in UK time, with summer time
    setenv("TZ", UK_TZ, 1);
    tzset();
    prefs.begin("panel", false);
    config_load();
    board_init();
    ui_create(prefs.getInt("brightness", 100), prefs.getBool("night", false));
    web_init(prefs);
    net_begin(prefs);
    n2k_begin();
    if (prefs.isKey("bmvkey")) bmv_begin(prefs.getString("bmvkey", "").c_str());
    hist_begin();
    sun_begin();
    prefs.remove("draws");   // readings kept by the old current learning
    check_clock_battery();   // before the time is set, which clears the chip's record
    if (uint32_t t = board_rtc_read()) hist_set_time(t, "the clock chip");
    else Log.println("Clock chip not set yet (or no coin cell)");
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

    if (web_loop()) {
        Log.println("Setup page idle for 15 minutes");
        ui_close_setup();
    }

    board_check_sleep(SCREEN_SLEEP_MS);
    lv_timer_handler();
    delay(5);
}
