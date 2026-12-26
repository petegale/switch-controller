#include "units.h"
#include "unit_settings.h"
#include "rules.h"
#include "alerts.h"
#include "sun_off.h"
#include "unit_msg.h"
#include "net.h"
#include <esp_heap_caps.h>

// ---------- switch units heard on the bus ----------

UnitList units;

void units_begin() {
    units.list = (Unit *)heap_caps_calloc(MAX_UNITS, sizeof(Unit), MALLOC_CAP_SPIRAM);
    if (!units.list) units.list = (Unit *)calloc(MAX_UNITS, sizeof(Unit));
}

Unit *unit_get(uint8_t id, bool create) {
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

bool unit_live(const Unit *u) {
    return u && u->lastSeen && millis() - u->lastSeen < NOSIGNAL_MS;
}

// The unit is heard but its relay board isn't answering, so it can't say what's on
bool board_lost(const Unit *u, int ch) {
    return u && ch <= 8 && !(u->avail & (1u << (ch - 1))) && u->reason[ch - 1] == FR_RELAY_BOARD;
}

bool is_alarm(int unit, int ch) {
    const Unit *u = unit >= 0 && unit <= 252 ? unit_get(unit, false) : nullptr;
    return u && ch <= 8 && u->alarmCh == ch && u->alarmUnit == unit;
}

// The channels the unit has, whether or not it can say what they're doing
uint32_t unit_channels(const Unit *u) {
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

bool unit_dup(const Unit *u) {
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

int highest_channel(uint32_t mask) { return mask ? 32 - __builtin_clz(mask) : 0; }

// ---------- circuits on the screen ----------

uint32_t tappedAt[MAX_CIRCUITS];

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
bool faultLatched[MAX_CIRCUITS];
uint8_t faultWhy[MAX_CIRCUITS];    // the last fault's reason, for the detail card
uint32_t faultAt[MAX_CIRCUITS];    // when it was first seen
uint32_t resetAt[MAX_CIRCUITS];    // reset while still on: forget the fault once it's off
static const uint32_t RESET_WAIT_MS = 10000;

static uint8_t unit_reason(const CircuitCfg &c) {
    const Unit *u = unit_get(c.unit, false);
    return (u && c.ch <= 8) ? u->reason[c.ch - 1] : FR_NONE;
}

CircuitState shown_state(int i) {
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

void refresh_states() {
    uint32_t now = millis();
    forget_old_reasons();
    check_failed();
    for (Unit &u : units) if (u.used && !unit_dup(&u)) u.dupUntil = 0;   // or it would seem to be in the future again after 25 days
    update_alert();
    for (int i = 0; i < cfg.n; i++) {
        CircuitState s = shown_state(i);
        if (tappedAt[i] && now - tappedAt[i] < TAP_HOLD_MS) continue;
        tappedAt[i] = 0;
        ui_set_state(i, s);
    }
}

// ---------- NMEA 2000 ----------

// A unit with sense wires reports a channel as on for the first half second, before it can say
// that no power came out. So "on" is believed from a report at least this long after the first.
static const uint32_t CONFIRM_MS = 1000;

// Channels that have come on and really have power: now switch off what their rules say. One in
// fault keeps waiting, so a light with a blown fuse never puts out the one it replaces.
static void confirm_on(Unit *u, uint32_t now) {
    for (int ch = 1; ch <= MAX_CH; ch++) {
        uint32_t bit = 1u << (ch - 1);
        if (!(u->toConfirm & bit) || !(u->on & bit) || now - u->okSince[ch - 1] < CONFIRM_MS) continue;
        u->toConfirm &= ~bit;
        int i = config_find(u->id, ch);
        if (i >= 0) rules_when_live(i, u->okSince[ch - 1]);
    }
}

void on_status(const tN2kMsg &msg) {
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

    uint32_t live = on | fault;   // fault = switched on, output dead
    for (int ch = 1; ch <= MAX_CH; ch++) {
        uint32_t bit = 1u << (ch - 1);
        if ((on & bit) && !(u->known && (u->on & bit))) u->okSince[ch - 1] = now;
    }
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
                if (!nowOn) test_over();   // it's off again: finished
            } else {
                if (nowOn) u->toConfirm |= bit;
                if (i >= 0) apply_rules(i, nowOn);
            }
        }
    } else {
        u->sawOn = 0;
        u->toConfirm = 0;
        for (int ch = 1; ch <= MAX_CH; ch++) u->onSince[ch - 1] = (live & (1u << (ch - 1))) ? stamp(now) : 0;
    }

    u->addr = msg.Source;
    u->lastSeen = now;
    u->known = true;
    u->avail = avail;
    u->on = on;
    u->fault = fault;
    u->toConfirm &= avail & live;
    confirm_on(u, now);
    sun_heard(u);
    refresh_states();
}

void send_settings_msg(uint8_t dest, uint8_t type, uint8_t instance, uint8_t value, uint8_t value2, uint16_t count) {
    tN2kMsg msg;
    msg.SetPGN(PGN_SETTINGS);
    msg.Priority = 6;
    msg.Destination = dest;
    msg.Add2ByteUInt(SETTINGS_PREFIX);
    msg.AddByte(type);
    msg.AddByte(instance);
    msg.AddByte(value);
    msg.AddByte(value2);
    msg.Add2ByteUInt(count);
    NMEA2000.SendMsg(msg);
}

void on_settings(const tN2kMsg &msg) {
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
    if (type == SCREEN_ALARM && msg.DataLen >= 8) {
        i = 4;
        uint8_t unit = msg.GetByte(i), ch = msg.GetByte(i);
        on_screen_alarm(unit, ch, msg.Get2ByteUInt(i));
        return;
    }
    if (type == SCREEN_SENSING && msg.DataLen >= 8) {
        uint8_t unit = msg.GetByte(i), mask = msg.GetByte(i);
        i = 6;
        on_screen_sensing(unit, mask, msg.Get2ByteUInt(i));
        return;
    }
    if (type != SETTINGS_REPORT) return;
    uint8_t instance = msg.GetByte(i);
    Unit *u = unit_get(instance, true);
    if (!u) return;
    u->addr = msg.Source;
    u->sense = msg.GetByte(i);
    u->jumper = msg.GetByte(i) & 1;
    u->alarmUnit = u->alarmCh = 0;
    if (msg.DataLen >= 8 && msg.Data[7] != 0xFF) { u->alarmUnit = msg.GetByte(i); u->alarmCh = msg.GetByte(i); }
    if (!u->settingsKnown) Log.printf("Switch unit %u: sensing %02X%s\n", instance, u->sense, u->jumper ? ", sense-off jumper fitted" : "");
    u->settingsKnown = true;
}

void ask_settings() {
    uint32_t now = millis();
    for (Unit &u : units) {
        if (!u.used || u.settingsKnown || !unit_live(&u) || now - u.lastAsk < 5000) continue;
        u.lastAsk = now;
        send_settings_msg(u.addr, GET_SETTINGS, u.id, 0xFF);
    }
}
