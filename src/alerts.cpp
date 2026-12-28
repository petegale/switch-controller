#include "alerts.h"
#include "rules.h"
#include "sun_off.h"
#include "unit_msg.h"
#include "bmv.h"
#include "board.h"
#include "history.h"
#include "net.h"
#include <esp_system.h>

// ---------- clock battery ----------

// Whether the clock chip's coin cell looked flat or missing when the screen was last powered
// up. Only a power-up tests the cell, so the answer is kept through other restarts.
bool clockBattBad = false;

void check_clock_battery() {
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
enum { AL_LAYOUT, AL_DUP, AL_LOST, AL_BATTERY, AL_RULE, AL_SENSE, AL_SUN, AL_CLOCK, AL_TEST, AL_KINDS };   // most serious first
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

void update_alert() {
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
    char off[48] = "";
    int no = 0, offs = 0;
    bool jumper = false;
    for (const Unit &u : units) {   // every unit, used on this screen or not
        if (!u.used || !unit_live(&u) || unit_dup(&u) || !(u.jumper || u.unsensed)) continue;
        put_bit(now[AL_SENSE], u.id);
        jumper |= u.jumper;
        if (no < (int)sizeof(off)) no += snprintf(off + no, sizeof(off) - no, "%s%u", offs++ ? ", " : "", u.id);
    }
    int fails = 0, firstFail = -1;
    for (int k = 0; k < MAX_FAILED; k++) {
        if (!failed[k].used) continue;
        put_bit(now[AL_RULE], k);
        if (!fails++) firstFail = k;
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
        a.minor = k >= AL_SENSE;   // these leave everything working, and a light left on is safe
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
        case AL_RULE: {
            const Failed &f = failed[firstFail];
            int i = config_find(f.unit, f.ch);
            char name[NAME_LEN + 8];
            if (i >= 0) strlcpy(name, cfg.c[i].name, sizeof(name));
            else snprintf(name, sizeof(name), "Unit %u.%u", f.unit, f.ch);
            const char *what = f.why == BY_SUN ? "Sunrise switch-off" : f.why == BY_TIMER ? "Timer" : f.why == BY_TEST ? "Test" : "Rule";
            int len = snprintf(a.what, sizeof(a.what), "%s didn't work: %s still %s", what, name, f.on ? "off" : "on");
            if (fails > 1 && len < (int)sizeof(a.what)) snprintf(a.what + len, sizeof(a.what) - len, ", and %d more", fails - 1);
            todo = "Try the switch, then check its switch unit.";
            break;
        }
        case AL_SENSE:
            snprintf(a.what, sizeof(a.what), "Unit%s %s sensing off: bench use only", offs > 1 ? "s" : "", off);
            todo = jumper ? "Faults won't show. Remove the sense-off jumper." : "Some faults won't show. Update its firmware.";
            break;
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
    if (s == CS_ON || s == CS_FAULT) {
        if (time_t at = sun_goes_off(i)) {
            struct tm l;
            localtime_r(&at, &l);
            add("Switches off at %02d:%02d.\n", l.tm_hour, l.tm_min);
        }
    }
    while (n > 0 && n <= (int)len && buf[n - 1] == '\n') buf[--n] = 0;   // no blank line at the end
}
