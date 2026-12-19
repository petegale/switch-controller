#include <Arduino.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <esp_heap_caps.h>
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
    uint8_t reason[8];           // fault reason per channel (FR_*), from the unit's fault report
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
    if ((u->on & bit) && c.ch <= 8 && u->reason[c.ch - 1] == FR_BYPASS) return CS_BYPASS;
    return (u->on & bit) ? CS_ON : CS_OFF;
}

// A circuit that faulted keeps its FAULT tag after it's switched off, until it next
// comes on with its output live.
static bool faultLatched[MAX_CIRCUITS];
static uint8_t faultWhy[MAX_CIRCUITS];    // the last fault's reason, for the detail card
static uint32_t faultAt[MAX_CIRCUITS];    // when it was first seen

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
    if (s == CS_ON) faultLatched[i] = false;
    return (s == CS_OFF && faultLatched[i]) ? CS_OFF_FAULT : s;
}

static void update_alert();

static void refresh_states() {
    uint32_t now = millis();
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

static void cancel_pending(uint8_t unit, uint8_t ch);

void on_switch(int circuit, bool on) {
    const CircuitCfg &c = cfg.c[circuit];
    cancel_pending(c.unit, c.ch);   // a tap overrides a rule still being retried
    bool sent = send_switch(c.unit, c.ch, on);
    tappedAt[circuit] = millis() ? millis() : 1;
    // Show the tap at once (a faulted circuit switched off goes to Off, keeping its tag).
    // If the command is lost, the next refresh after TAP_HOLD_MS puts it right.
    ui_set_state(circuit, on ? CS_ON : (faultLatched[circuit] ? CS_OFF_FAULT : CS_OFF));
    Log.printf("Unit %u ch %u (%s): %s%s\n", c.unit, c.ch, c.name, on ? "ON" : "OFF",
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
                Log.printf("Rule: unit %u ch %u still not %s after 4 tries, giving up\n", p.unit, p.ch, p.on ? "on" : "off");
                p.used = false;
            } else {
                p.tries++;
                p.at = now;
                Log.printf("Rule: unit %u ch %u not %s yet, sending again\n", p.unit, p.ch, p.on ? "on" : "off");
                send_switch(p.unit, p.ch, p.on);
            }
        }
    }
}

static void rule_switch(const char *why, const char *from, CircuitRef r, bool on) {
    int i = config_find(ref_unit(r), ref_ch(r));
    Log.printf("Rule (%s %s): unit %u ch %u%s%s %s\n", from, why, ref_unit(r), ref_ch(r),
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
            Log.printf("Timer: %s on for %u min, switching off\n", c.name, c.timer_min);
            send_switch(c.unit, c.ch, false);
            since = (now - limit + TIMER_RETRY_MS) | 1;   // try again later if it's still on
        }
    }
}

static bool testMode = false;   // made-up battery, tanks and history; the switch stays on across restarts

// ---------- what each circuit draws ----------
//
// When a circuit switches, the battery current from the BMV just before is compared
// with a few seconds after. The reading is thrown away if anything else switched in
// that time, or the current was jumping about beforehand (engine charging, autopilot
// working). Each good reading goes into a running average, with the lowest and
// highest, so a fridge or VHF, caught at random points in their cycle, settles on a
// typical figure. The last 100 readings count most, so a changed bulb shows through.

static const uint32_t DRAW_BEFORE_MS = 6000, DRAW_GAP_MS = 1000;      // before: 6 s to 1 s before the switch
static const uint32_t DRAW_SETTLE_MS = 3000, DRAW_AFTER_MS = 9000;    // after: 3 s to 9 s after

struct AmpSample { uint32_t at; float amps; };
static AmpSample ampRing[48];   // every half second: 24 s
static int ampHead = 0;

struct DrawEvent { bool used; int16_t circuit; bool on; uint32_t at; };
static DrawEvent drawEvents[8];
static uint32_t lastSwitchAt[8];   // any switch at all, to spot two at once
static int lastSwitchHead = 0;

struct DrawSaved { uint16_t ref, n; float sum, lo, hi; };
static DrawSaved draws[MAX_CIRCUITS];

static void draws_save() { prefs.putBytes("draws", draws, sizeof(draws)); }

static DrawSaved *draw_find(int circuit, bool make) {
    uint16_t ref = make_ref(cfg.c[circuit].unit, cfg.c[circuit].ch);
    for (DrawSaved &d : draws) if (d.n && d.ref == ref) return &d;
    if (!make) return nullptr;
    for (DrawSaved &d : draws) {
        if (d.n && config_find(ref_unit(d.ref), ref_ch(d.ref)) >= 0) continue;   // in use
        d = { ref, 0, 0, 0, 0 };
        return &d;
    }
    return nullptr;
}

// Called every half second
static void sample_amps() {
    float v, a;
    uint32_t age;
    if (testMode || !bmv_reading(v, a, age) || age > 3000) return;
    ampRing[ampHead] = { millis() | 1, a };
    ampHead = (ampHead + 1) % (int)(sizeof(ampRing) / sizeof(ampRing[0]));
}

// Mean, lowest and highest of the samples between two times; false if too few
static bool amps_between(uint32_t from, uint32_t to, float &mean, float &lo, float &hi) {
    int n = 0; float sum = 0; lo = 1e9; hi = -1e9;
    for (const AmpSample &s : ampRing) {
        if (!s.at || (int32_t)(s.at - from) < 0 || (int32_t)(to - s.at) < 0) continue;
        n++; sum += s.amps;
        if (s.amps < lo) lo = s.amps;
        if (s.amps > hi) hi = s.amps;
    }
    if (n < 4) return false;
    mean = sum / n;
    return true;
}

// A circuit's unit reported it on or off (not a fault: no output means no draw)
static void draw_switched(int circuit, bool on, bool fault, bool alone) {
    uint32_t now = millis();
    lastSwitchAt[lastSwitchHead] = now | 1;
    lastSwitchHead = (lastSwitchHead + 1) % 8;
    if (circuit < 0 || fault || !alone || testMode || !bmv_configured()) return;
    for (DrawEvent &e : drawEvents) {
        if (e.used) continue;
        e = { true, (int16_t)circuit, on, now };
        return;
    }
}

static void check_draws() {
    uint32_t now = millis();
    for (DrawEvent &e : drawEvents) {
        if (!e.used || now - e.at < DRAW_AFTER_MS + 600) continue;
        e.used = false;
        if (e.circuit >= cfg.n) continue;
        const char *name = cfg.c[e.circuit].name;
        // Anything else switch while it was being measured?
        bool other = false;
        for (uint32_t t : lastSwitchAt)
            if (t && t != (e.at | 1) && (int32_t)(t - (e.at - DRAW_BEFORE_MS)) >= 0 && (int32_t)(e.at + DRAW_AFTER_MS - t) >= 0) other = true;
        float b, blo, bhi, a, alo, ahi;
        if (other) { Log.printf("Draw: %s not measured (something else switched too)\n", name); continue; }
        if (!amps_between(e.at - DRAW_BEFORE_MS, e.at - DRAW_GAP_MS, b, blo, bhi) ||
            !amps_between(e.at + DRAW_SETTLE_MS, e.at + DRAW_AFTER_MS, a, alo, ahi)) {
            Log.printf("Draw: %s not measured (not enough battery readings)\n", name);
            continue;
        }
        if (bhi - blo > 0.3f + 0.1f * fabsf(b)) {
            Log.printf("Draw: %s not measured (current unsteady beforehand, %.2f to %.2f A)\n", name, blo, bhi);
            continue;
        }
        float draw = e.on ? b - a : a - b;   // amps: + is charging, so a load makes it fall
        if (draw < -0.3f) {
            Log.printf("Draw: %s not measured (current went the wrong way, %.2f A)\n", name, draw);
            continue;
        }
        if (draw < 0) draw = 0;
        DrawSaved *d = draw_find(e.circuit, true);
        if (!d) continue;
        if (d->n == 0) { d->lo = d->hi = draw; }
        if (d->n >= 100) { d->sum *= 0.99f; d->n = 99; }   // the last 100 count most
        d->sum += draw; d->n++;
        if (draw < d->lo) d->lo = draw;
        if (draw > d->hi) d->hi = draw;
        draws_save();
        Log.printf("Draw: %s %.2f A (switched %s); average now %.2f A from %u\n", name, draw,
                   e.on ? "on" : "off", d->sum / d->n, d->n);
    }
}

// For the card and the setup page; false if nothing measured yet
bool circuit_draw(int circuit, float &avg, float &lo, float &hi, int &n) {
    if (circuit < 0 || circuit >= cfg.n) return false;
    const DrawSaved *d = draw_find(circuit, false);
    if (!d) return false;
    avg = d->sum / d->n; lo = d->lo; hi = d->hi; n = d->n;
    return true;
}

// Varies: the readings spread more than half an amp and a third of the average
static bool draw_varies(float avg, float lo, float hi) { return hi - lo > 0.5f && hi - lo > 0.33f * avg; }

void panel_reset_draw(int circuit) {
    if (circuit < 0) { memset(draws, 0, sizeof(draws)); Log.println("Draw: all readings cleared"); }
    else if (circuit < cfg.n) {
        if (DrawSaved *d = draw_find(circuit, false)) memset(d, 0, sizeof(*d));
        Log.printf("Draw: %s readings cleared\n", cfg.c[circuit].name);
    }
    draws_save();
}

static void draws_begin() {
    if (prefs.getBytesLength("draws") == sizeof(draws)) prefs.getBytes("draws", draws, sizeof(draws));
}

static void draws_report() {
    for (int i = 0; i < cfg.n; i++) {
        float avg, lo, hi; int n;
        if (circuit_draw(i, avg, lo, hi, n)) Log.printf("%s: %.2f A average, %.2f to %.2f, %d readings\n", cfg.c[i].name, avg, lo, hi, n);
        else Log.printf("%s: not measured yet\n", cfg.c[i].name);
    }
}

// ---------- sunset timer ----------
//
// A circuit with the sunset timer (the anchor light) can switch on a set time before
// sunset and off a set time after sunrise, every night until the timer is cancelled.
// Sunrise and sunset come from the clock and the boat's last position, both kept through
// a power cut, so it works with the instruments off. Switching by hand wins until the
// next sunset or sunrise. If the screen was off at the moment, it catches up when it
// starts, as long as it's still between the two.

static float boatLat = NAN, boatLon = NAN;

static void save_position(double lat, double lon, const char *from) {
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return;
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

static const int MAX_SUN = 4;
struct SunSaved { uint16_t ref; uint8_t armed, use_on, use_off, spare; int16_t before, after; uint32_t did_on, did_off; };
static SunSaved sun[MAX_SUN];

static SunSaved *sun_find(int circuit, bool make) {
    uint16_t ref = make_ref(cfg.c[circuit].unit, cfg.c[circuit].ch);
    for (SunSaved &t : sun) if (t.ref == ref) return &t;
    if (!make) return nullptr;
    for (SunSaved &t : sun) {
        // A free slot, or one for a circuit no longer set up for the timer
        int i = t.ref ? config_find(ref_unit(t.ref), ref_ch(t.ref)) : -1;
        if (t.ref && i >= 0 && cfg.c[i].sun_timer) continue;
        t = { ref, 0, 1, 1, 0, 30, 30, 0, 0 };
        return &t;
    }
    return nullptr;
}

static void sun_save() { prefs.putBytes("suntimer", sun, sizeof(sun)); }

// The switch-on time for the evening of UTC day d, and the switch-off time the morning of d
static bool sun_on_at(uint32_t d, const SunSaved &t, uint32_t &at) {
    uint32_t r, s;
    if (!sun_rise_set(d, boatLat, boatLon, r, s)) return false;
    at = s - t.before * 60;
    return true;
}
static bool sun_off_at(uint32_t d, const SunSaved &t, uint32_t &at) {
    uint32_t r, s;
    if (!sun_rise_set(d, boatLat, boatLon, r, s)) return false;
    at = r + t.after * 60;
    return true;
}

bool sun_timer_get(int circuit, SunTimerView &v) {
    if (circuit < 0 || circuit >= cfg.n || !cfg.c[circuit].sun_timer) return false;
    const SunSaved *t = sun_find(circuit, false);
    SunSaved def = { 0, 0, 1, 1, 0, 30, 30, 0, 0 };
    if (!t) t = &def;
    v.armed = t->armed; v.use_on = t->use_on; v.use_off = t->use_off;
    v.before = t->before; v.after = t->after;
    v.next_on = v.next_off = 0;
    uint32_t now = hist_now();
    v.ready = now && !isnan(boatLat);
    if (!v.ready) return true;
    // The next of each, from today or tomorrow
    uint32_t today = now / 86400, at;
    for (uint32_t d = today - 1; d <= today + 2 && !v.next_on; d++) if (sun_on_at(d, *t, at) && at > now) v.next_on = at;
    for (uint32_t d = today - 1; d <= today + 2 && !v.next_off; d++) if (sun_off_at(d, *t, at) && at > now) v.next_off = at;
    return true;
}

bool sun_timer_armed(int circuit) {
    if (circuit < 0 || circuit >= cfg.n || !cfg.c[circuit].sun_timer) return false;
    const SunSaved *t = sun_find(circuit, false);
    return t && t->armed && (t->use_on || t->use_off);
}

void sun_timer_set(int circuit, const SunTimerView &v) {
    SunSaved *t = sun_find(circuit, true);
    if (!t) return;
    bool arming = v.armed && !t->armed;
    t->armed = v.armed; t->use_on = v.use_on; t->use_off = v.use_off;
    t->before = constrain(v.before, 0, 120); t->after = constrain(v.after, 0, 120);
    if (arming) {
        // Times already past don't count: it starts with the next one
        uint32_t now = hist_now();
        t->did_on = t->did_off = now;
        Log.printf("Sunset timer set for %s\n", cfg.c[circuit].name);
    } else if (!v.armed) {
        Log.printf("Sunset timer cancelled for %s\n", cfg.c[circuit].name);
    }
    sun_save();
}

static void check_sun_timers() {
    uint32_t now = hist_now();
    if (!now || isnan(boatLat)) return;
    uint32_t today = now / 86400;
    for (SunSaved &t : sun) {
        if (!t.ref || !t.armed) continue;
        int i = config_find(ref_unit(t.ref), ref_ch(t.ref));
        if (i < 0 || !cfg.c[i].sun_timer) continue;
        for (uint32_t d = today - 1; d <= today; d++) {
            uint32_t on, off_next, off, on_same;
            // Evening of day d to the next morning: on
            if (t.use_on && sun_on_at(d, t, on) && sun_off_at(d + 1, t, off_next) &&
                on <= now && now < off_next && t.did_on < on) {
                t.did_on = on;
                sun_save();
                Log.printf("Sunset timer: %s on\n", cfg.c[i].name);
                want_switch(ref_unit(t.ref), ref_ch(t.ref), true);
            }
            // Morning of day d to that evening: off
            if (t.use_off && sun_off_at(d, t, off) && sun_on_at(d, t, on_same) &&
                off <= now && now < on_same && t.did_off < off) {
                t.did_off = off;
                sun_save();
                Log.printf("Sunrise timer: %s off\n", cfg.c[i].name);
                want_switch(ref_unit(t.ref), ref_ch(t.ref), false);
            }
        }
    }
}

static void sun_begin() {
    if (prefs.isKey("lat")) { boatLat = prefs.getFloat("lat", NAN); boatLon = prefs.getFloat("lon", NAN); }
    if (prefs.getBytesLength("suntimer") == sizeof(sun)) prefs.getBytes("suntimer", sun, sizeof(sun));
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
        SunTimerView v;
        if (!sun_timer_get(i, v)) continue;
        hm(v.next_on, a); hm(v.next_off, b);
        Log.printf("%s: timer %s; on %s at %s (%d min before sunset), off %s at %s (%d min after sunrise)\n",
                   cfg.c[i].name, v.armed ? "set" : "not set", v.use_on ? "yes" : "no", a, v.before,
                   v.use_off ? "yes" : "no", b, v.after);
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
        uint32_t changed = (live ^ (u->on | u->fault)) & avail & u->avail;
        for (int ch = 1; ch <= MAX_CH; ch++) {
            uint32_t bit = 1u << (ch - 1);
            if (fault & bit & ~u->fault) {
                int i = config_find(instance, ch);
                Log.printf("Unit %u ch %u%s%s: FAULT reported\n", instance, ch, i >= 0 ? " " : "", i >= 0 ? cfg.c[i].name : "");
            }
            if (!(changed & bit)) continue;
            bool nowOn = live & bit;
            u->onSince[ch - 1] = nowOn ? (now | 1) : 0;
            int i = config_find(instance, ch);
            draw_switched(i, nowOn, (fault | u->fault) & bit, __builtin_popcount(changed) == 1);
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
    uint8_t type = msg.GetByte(i);
    if (type == FAULT_REPORT) {
        Unit *u = unit_get(msg.GetByte(i), false);
        if (!u || unit_dup(u)) return;
        for (int k = 0; k < 4; k++) {
            uint8_t b = msg.GetByte(i);
            u->reason[2 * k] = b & 0x0F;
            u->reason[2 * k + 1] = b >> 4;
        }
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
    static const char *NAMES[] = { "FUEL", "WATER", "GREY", "LIVE WELL", "OIL", "BLACK", "PETROL" };
    static const uint8_t ORDER[] = { 0, 6, 1, 2, 5, 4, 3 };   // fuel first, then water, then waste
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

// ---------- header warning and detail card ----------

// Units used on this screen that have no signal or a duplicate ID, then a lost layout
static void update_alert() {
    static bool started = false;
    if (!started && millis() >= NOSIGNAL_MS) started = true;
    char dup[48] = "", lost[48] = "";
    int nd = 0, nl = 0;
    uint8_t seen[MAX_CIRCUITS]; int ns = 0;
    for (int i = 0; i < cfg.n; i++) {
        uint8_t id = cfg.c[i].unit;
        bool done = false;
        for (int k = 0; k < ns; k++) done |= seen[k] == id;
        if (done) continue;
        seen[ns++] = id;
        const Unit *u = unit_get(id, false);
        if (unit_dup(u)) {
            nd += snprintf(dup + nd, sizeof(dup) - nd, "%s%u", nd ? ", " : "", id);
        } else if (started && !unit_live(u)) {
            nl += snprintf(lost + nl, sizeof(lost) - nl, "%s%u", nl ? ", " : "", id);
        }
        if (nd >= (int)sizeof(dup) || nl >= (int)sizeof(lost)) break;
    }
    BmvData bd;
    uint32_t bage;
    uint16_t alarm = bmv_data(bd, bage) ? bd.alarm : 0;
    static uint16_t lastAlarm = 0;
    if (alarm && alarm != lastAlarm) board_wake();   // a new battery alarm: light the screen
    lastAlarm = alarm;
    char text[96];
    if (nd)            snprintf(text, sizeof(text), LV_SYMBOL_WARNING " Unit %s: two devices have this ID", dup);
    else if (nl)       snprintf(text, sizeof(text), LV_SYMBOL_WARNING " No signal from unit %s", lost);
    else if (alarm)    snprintf(text, sizeof(text), LV_SYMBOL_WARNING " Battery: %s", bmv_alarm_name(alarm));
    else if (cfg_lost) snprintf(text, sizeof(text), LV_SYMBOL_WARNING " Saved layout lost: defaults shown");
    else               text[0] = 0;
    ui_set_alert(text);
}

static void fmt_age(char *buf, size_t len, uint32_t ms) {
    uint32_t m = ms / 60000;
    if (m < 1)            snprintf(buf, len, "under a minute");
    else if (m < 60)      snprintf(buf, len, "%lu min", (unsigned long)m);
    else if (m < 48 * 60) snprintf(buf, len, "%lu h %lu min", (unsigned long)(m / 60), (unsigned long)(m % 60));
    else                  snprintf(buf, len, "%lu days", (unsigned long)(m / 1440));
}

static const char *ref_name(CircuitRef r, char *buf, size_t len) {
    int j = config_find(ref_unit(r), ref_ch(r));
    if (j >= 0) return cfg.c[j].name;
    snprintf(buf, len, "unit %u ch %u", ref_unit(r), ref_ch(r));
    return buf;
}

// What the sensing saw, and what to check, for each fault reason. Each says what was
// measured, so the card needs no separate line about sensing.
static const char *const WHY_TEXT[] = {
    "Output sensing enabled, but no output voltage detected.",
    "Output sensing enabled: output voltage was detected, then lost while switched on.",
    "Output sensing enabled, but no output voltage detected.",
    "Output sensing enabled: output voltage lost on several circuits at the same moment.",
    "Output sensing enabled: switched off, but output voltage still detected.",
    "Relay board not responding: relay state unknown.",
};
static const char *const CHECK_TEXT[] = {
    "the circuit's fuse, then its relay.",
    "the circuit's fuse, then the wiring to the load for a short.",
    "the circuit's fuse, then the relay and the sense wire.",
    "the feed to the fuse block: main fuse and isolator.",
    "for a bypass fuse fitted, a stuck relay or a feed from elsewhere.",
    "power to the switch unit, then restart it.",
};

void circuit_detail(int i, char *buf, size_t len) {
    const CircuitCfg &c = cfg.c[i];
    const Unit *u = unit_get(c.unit, false);
    uint32_t bit = 1u << (c.ch - 1);
    uint32_t now = millis();
    char age[32];
    int n = snprintf(buf, len, "Unit %u, channel %u\n", c.unit, c.ch);
    auto add = [&](const char *fmt, auto... a) { if (n < (int)len) n += snprintf(buf + n, len - n, fmt, a...); };

    // How this channel's output is checked, for On and Off
    const char *sense_on = "", *sense_off = "";
    if (u && u->settingsKnown) {
        if (u->jumper) {
            sense_on = sense_off = "Output sensing off (jumper fitted): showing the commanded state.";
        } else if (u->sense & bit) {
            sense_on = "Output sensing enabled: output voltage detected.";
            sense_off = "Output sensing enabled: no output voltage detected.";
        } else {
            sense_on = sense_off = "Output sensing off: showing the commanded state.";
        }
    }

    CircuitState s = shown_state(i);
    uint8_t why = faultWhy[i] < 6 ? faultWhy[i] : 0;
    switch (s) {
        case CS_NOSIGNAL:
            if (u && u->lastSeen) { fmt_age(age, sizeof(age), now - u->lastSeen); add("No signal from unit %u for %s.\n", c.unit, age); }
            else add("Unit %u hasn't been heard on the bus.\n", c.unit);
            add("Check the switch unit's power and its NMEA 2000 cable.\n");
            break;
        case CS_DUPLICATE:
            add("Two devices are reporting unit %u (addresses %u and %u).\n", c.unit, u->src[0].addr, u->src[1].addr);
            add("Give one of them a different ID.\n");
            break;
        case CS_FAULT:
            fmt_age(age, sizeof(age), now - faultAt[i]);
            add("FAULT, %s ago.\n%s\nCheck %s\n", age, WHY_TEXT[why], CHECK_TEXT[why]);
            break;
        case CS_OFF_FAULT:
            fmt_age(age, sizeof(age), now - faultAt[i]);
            add("Off. Faulted when last on, %s ago:\n%s\nCheck %s\n", age, WHY_TEXT[why], CHECK_TEXT[why]);
            break;
        case CS_BYPASS:
            add("BYPASS. %s\nSwitching it off from here won't cut the power.\nCheck %s\n", WHY_TEXT[FR_BYPASS], CHECK_TEXT[FR_BYPASS]);
            break;
        case CS_ON:
            if (u && u->onSince[c.ch - 1]) { fmt_age(age, sizeof(age), now - u->onSince[c.ch - 1]); add("On for %s.\n", age); }
            else add("On.\n");
            if (*sense_on) add("%s\n", sense_on);
            break;
        default:
            add("Off.\n");
            if (*sense_off) add("%s\n", sense_off);
    }

    if (c.timer_min) {
        uint32_t since = u ? u->onSince[c.ch - 1] : 0;
        uint32_t limit = c.timer_min * 60000UL;
        if (since && (s == CS_ON || s == CS_FAULT) && now - since < limit) {
            fmt_age(age, sizeof(age), limit - (now - since));
            add("Switches off in %s.\n", age);
        } else {
            add("Switches off after %u min on.\n", c.timer_min);
        }
    }
    // What it draws, learned from the battery monitor each time it switches
    if (bmv_configured()) {
        float avg, lo, hi; int dn;
        if (!circuit_draw(i, avg, lo, hi, dn)) add("Draw not measured yet: it's learned each time this switches.\n");
        else if (draw_varies(avg, lo, hi)) add("Draws %.1f to %.1f A, average %.1f A (%d reading%s).\n", lo, hi, avg, dn, dn == 1 ? "" : "s");
        else add("Draws about %.1f A (%d reading%s).\n", avg, dn, dn == 1 ? "" : "s");
    }
    char nb[24];
    if (c.n_off) {
        add("Turns off: ");
        for (int j = 0; j < c.n_off; j++) add("%s%s", j ? ", " : "", ref_name(c.off[j], nb, sizeof(nb)));
        add(".\n");
    }
    if (c.n_with) {
        add("Comes on and off with it: ");
        for (int j = 0; j < c.n_with; j++) add("%s%s", j ? ", " : "", ref_name(c.with[j], nb, sizeof(nb)));
        add(".\n");
    }
    if (c.confirm) add("Asks before switching.\n");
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
    JsonArray dr = d["draws"].to<JsonArray>();
    for (int i = 0; i < cfg.n; i++) {
        float avg, lo, hi; int n;
        JsonObject o = dr.add<JsonObject>();
        char k[12];
        snprintf(k, sizeof(k), "%u.%u", cfg.c[i].unit, cfg.c[i].ch);
        o["c"] = k;
        if (!circuit_draw(i, avg, lo, hi, n)) continue;
        o["n"] = n;
        o["avg"] = roundf(avg * 100) / 100;
        o["lo"] = roundf(lo * 100) / 100;
        o["hi"] = roundf(hi * 100) / 100;
        o["varies"] = draw_varies(avg, lo, hi);
    }
    serializeJson(d, out);
}

bool panel_apply_config(const String &json, char *err, size_t errlen) {
    if (!config_from_json(json.c_str(), json.length(), cfg, err, errlen)) return false;
    if (!config_save()) { snprintf(err, errlen, "Couldn't save to the screen's memory"); return false; }
    Log.printf("Layout saved: %u circuits in %u groups\n", cfg.n, cfg.n_groups);
    memset(tappedAt, 0, sizeof(tappedAt));
    memset(faultLatched, 0, sizeof(faultLatched));
    memset(faultWhy, 0, sizeof(faultWhy));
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
    prefs.putBool("test", on);   // kept across restarts: "TEST DATA" shows in the header while on
    memset(tanks, 0, sizeof(tanks));
    hist_demo(on);
    ui_set_test_data(on);
    test_tick();
    Log.printf("Test data %s\n", on ? "on: made-up battery, tanks and history" : "off");
}

void run_command(const char *line) {
    if (!strcmp(line, "test on")) panel_set_test(true);
    else if (!strcmp(line, "test off")) panel_set_test(false);
    else if (!strcmp(line, "memory")) print_memory("now");
    else if (!strcmp(line, "restart")) { Log.println("Restarting"); delay(200); ESP.restart(); }
    else if (!strcmp(line, "sun")) sun_report();
    else if (!strcmp(line, "draws")) draws_report();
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
    else if (line[0]) Log.println("Commands: test on, test off, memory, restart, swipetest, pagetest, idletest, sun, position <lat> <lon>, draws");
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
    draws_begin();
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
        check_sun_timers();
        sample_amps();
        check_draws();
        check_pending();
        test_tick();
        update_battery();
        ask_settings();
        ui_tick();
    }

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
