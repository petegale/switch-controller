#include "unit_settings.h"
#include "unit_msg.h"
#include "web.h"
#include "net.h"

// The screens keep these and give them to the units, so there's one place to set everything up. A
// unit that's new, a replacement, or was off when something changed is put right whatever it had
// before. A new screen takes what the units have.
// With two screens the newest setting wins, by a count of its changes.
struct Setting { uint16_t value, count; };

static bool haveAlarm = false;
static Setting alarm_;                    // unit << 8 | channel. Channel 9 = each unit's own buzzer (unit 255)
struct Sensing { uint8_t id; Setting s; };   // value: bit 0 = channel 1
static Sensing sensing[MAX_UNITS];
static int nSensing = 0;

static bool settled = false;              // had time to hear from the other screen
static bool tellScreens = true;
static const uint32_t SETTLE_MS = 15000, TELL_SCREENS_MS = 10000;

void unit_settings_begin() {
    haveAlarm = prefs.getBytesLength("alarm") == sizeof(alarm_);
    if (haveAlarm) prefs.getBytes("alarm", &alarm_, sizeof(alarm_));
    size_t len = prefs.getBytesLength("sensing");
    if (len > sizeof(sensing) || len % sizeof(Sensing)) return;
    nSensing = len / sizeof(Sensing);
    if (len) prefs.getBytes("sensing", sensing, len);
}

static void save_alarm(uint8_t unit, uint8_t ch, uint16_t count) {
    alarm_ = { (uint16_t)(unit << 8 | ch), count };
    haveAlarm = true;
    prefs.putBytes("alarm", &alarm_, sizeof(alarm_));
    if (ch == 9) Log.println("Fault alarm: the switch units' buzzers");
    else Log.printf("Fault alarm: unit %u channel %u\n", unit, ch);
}

static Sensing *find_sensing(uint8_t id) {
    for (int i = 0; i < nSensing; i++) if (sensing[i].id == id) return &sensing[i];
    return nullptr;
}

static void save_sensing(uint8_t id, uint8_t mask, uint16_t count) {
    Sensing *p = find_sensing(id);
    if (!p && nSensing < MAX_UNITS) p = &sensing[nSensing++];
    for (int i = 0; !p && i < MAX_UNITS; i++) if (!unit_live(unit_get(sensing[i].id, false))) p = &sensing[i];   // full: a unit that's gone
    if (!p) return;
    *p = { id, { mask, count } };
    prefs.putBytes("sensing", sensing, nSensing * sizeof(Sensing));
    Log.printf("Sensing for unit %u: %02X\n", id, mask);
}

// Equal counts: two new screens, which took different settings from the units. Any rule will do if
// both use it. The lower one is less likely to be from a blank unit, which has 255 for both.
static bool newer(Setting a, Setting b) { return a.count != b.count ? a.count > b.count : a.value < b.value; }
static bool same(Setting a, Setting b) { return a.count == b.count && a.value == b.value; }

void on_screen_alarm(uint8_t unit, uint8_t ch, uint16_t count) {
    Setting s = { (uint16_t)(unit << 8 | ch), count };
    if (ch < 1 || ch > 9 || (haveAlarm && same(s, alarm_))) return;
    if (!haveAlarm || newer(s, alarm_)) save_alarm(unit, ch, count);
    else tellScreens = true;
}

void on_screen_sensing(uint8_t unit, uint8_t mask, uint16_t count) {
    Setting s = { mask, count };
    const Sensing *p = find_sensing(unit);
    if (p && same(s, p->s)) return;
    if (!p || newer(s, p->s)) save_sensing(unit, mask, count);
    else tellScreens = true;
}

void check_unit_settings() {
    uint32_t now = millis();
    static uint32_t startedAt = now, toldAt = 0;
    if (now - startedAt >= SETTLE_MS) settled = true;
    if (tellScreens || now - toldAt >= TELL_SCREENS_MS) {
        tellScreens = false;
        toldAt = now;
        if (haveAlarm) send_settings_msg(0xFF, SCREEN_ALARM, 0xFF, alarm_.value >> 8, alarm_.value & 0xFF, alarm_.count);
        for (int i = 0; i < nSensing; i++) send_settings_msg(0xFF, SCREEN_SENSING, sensing[i].id, sensing[i].s.value, 0xFF, sensing[i].s.count);
    }
    if (!settled) return;
    const Unit *siren = nullptr;
    for (Unit &u : units) {
        if (!u.used || !unit_live(&u) || unit_dup(&u) || !u.settingsKnown) continue;
        const Sensing *p = find_sensing(u.id);
        bool tell = false;
        if (!p) save_sensing(u.id, u.sense, 0);
        else if (p->s.value != u.sense) {
            tell = true;
            send_settings_msg(u.addr, SET_SENSING, u.id, p->s.value);
        }
        if (u.alarmCh && haveAlarm && (u.alarmUnit << 8 | u.alarmCh) != alarm_.value) {
            tell = true;
            send_settings_msg(u.addr, SET_ALARM, u.id, alarm_.value >> 8, alarm_.value & 0xFF);
        }
        if (!haveAlarm && u.alarmCh && u.alarmCh != 9 && (!siren || u.id < siren->id)) siren = &u;
        if (!tell) continue;
        Log.printf("Sending switch unit %u its settings\n", u.id);
        u.settingsKnown = false;   // it reports back; asked again if that's lost
        u.lastAsk = now;
    }
    if (siren) save_alarm(siren->alarmUnit, siren->alarmCh, 0);
}

static void changed() {
    settled = tellScreens = true;
    check_unit_settings();
}

bool panel_set_sensing(int unit, int mask, char *err, size_t errlen) {
    const Unit *u = (unit >= 0 && unit <= 252) ? unit_get(unit, false) : nullptr;
    if (!unit_live(u)) { snprintf(err, errlen, "Switch unit %d isn't on the bus", unit); return false; }
    if (mask < 0 || mask > 255) { snprintf(err, errlen, "Bad sensing value"); return false; }
    const Sensing *p = find_sensing(unit);
    save_sensing(unit, mask, p ? p->s.count + 1 : 1);
    changed();
    return true;
}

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
    bool any = false;
    for (Unit &u : units) any |= u.used && unit_live(&u) && u.alarmCh;
    if (!any) { snprintf(err, errlen, "No switch unit with a fault alarm is on the bus"); return false; }
    save_alarm(unit, ch, haveAlarm ? alarm_.count + 1 : 1);
    changed();
    return true;
}
