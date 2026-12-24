#include "rules.h"
#include "web.h"
#include "net.h"

// A timer that switched a circuit off tries again this often if it's still on.
static const uint32_t TIMER_RETRY_MS = 30000;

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

void on_switch(int circuit, bool on) {
    const CircuitCfg &c = cfg.c[circuit];
    bool sent = want_switch(c.unit, c.ch, on, BY_TAP);   // overrides a rule still being retried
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
struct Pending { bool used; Why why; uint8_t unit, ch; bool on; uint8_t tries; uint32_t at, first; };
static Pending pending[2 * MAX_CIRCUITS];   // one for each channel at most; rules can switch channels not on the screen
static const uint32_t TAP_RETRY_MS = 400, RULE_RETRY_MS = 2000;

static void cancel_pending(uint8_t unit, uint8_t ch) {
    for (Pending &p : pending) if (p.used && p.unit == unit && p.ch == ch) p.used = false;
}

bool is_pending(uint8_t unit, uint8_t ch) {
    for (const Pending &p : pending) if (p.used && p.unit == unit && p.ch == ch) return true;
    return false;
}

Failed failed[MAX_FAILED];

static void forget_failed(uint8_t unit, uint8_t ch) {
    for (Failed &f : failed) if (f.used && f.unit == unit && f.ch == ch) f.used = false;
}

static void note_failed(Why why, uint8_t unit, uint8_t ch, bool on) {
    for (const Failed &f : failed) if (f.used && f.unit == unit && f.ch == ch && f.on == on) return;
    forget_failed(unit, ch);
    for (Failed &f : failed) if (!f.used) { f = { true, why, unit, ch, on }; return; }
}

// Whether a unit says a channel is as wanted. Fault counts as on.
static bool is_switched(const Unit *u, uint8_t ch, bool on) {
    uint32_t bit = 1u << (ch - 1);
    return u && u->known && !unit_dup(u) && (u->avail & bit) && (bool)((u->on | u->fault) & bit) == on;
}

void check_failed() {
    for (Failed &f : failed) {
        const Unit *u = f.used ? unit_get(f.unit, false) : nullptr;
        if (unit_live(u) && is_switched(u, f.ch, f.on)) f.used = false;
    }
}

bool want_switch(uint8_t unit, uint8_t ch, bool on, Why why) {
    cancel_pending(unit, ch);
    // Trying the same again keeps the alert, so it doesn't come and go
    for (Failed &f : failed)
        if (f.used && f.unit == unit && f.ch == ch && (why == BY_TAP || f.on != on)) f.used = false;
    bool kept = false;
    for (Pending &p : pending) {
        if (p.used) continue;
        p = { true, why, unit, ch, on, 1, millis(), millis() };
        kept = true;
        break;
    }
    bool sent = send_switch(unit, ch, on);
    if (!kept && why != BY_TAP) note_failed(why, unit, ch, on);   // can't be checked: the alert goes if it did work
    return sent;
}

void check_pending() {
    uint32_t now = millis();
    for (Pending &p : pending) {
        if (!p.used) continue;
        const Unit *u = unit_get(p.unit, false);
        const bool tap = p.why == BY_TAP;
        const char *who = tap ? "Tap" : "Rule";
        // Only a report heard since the command counts: an older one may be out of date
        bool heard = unit_live(u) && (int32_t)(u->lastSeen - p.at) > 0;
        if (heard && is_switched(u, p.ch, p.on)) {
            p.used = false;   // done
        } else if (now - p.at >= (tap ? TAP_RETRY_MS : RULE_RETRY_MS)) {
            if (p.tries >= (tap ? 3 : 4) || (tap && now - p.first >= TAP_HOLD_MS)) {
                Log.printf("%s: unit %u ch %u still not %s after %u tries, giving up\n", who, p.unit, p.ch, p.on ? "on" : "off", p.tries);
                p.used = false;
                if (!tap) note_failed(p.why, p.unit, p.ch, p.on);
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
    want_switch(ref_unit(r), ref_ch(r), on, BY_RULE);
}

// ---------- channel test (setup page) ----------
//
// Switches a channel on for 3 seconds, to see what's wired to it. Its rules don't run.
static struct { bool used, ending; uint8_t unit, ch; uint32_t at; } chTest;
static const uint32_t TEST_ON_MS = 3000, TEST_END_MS = 10000;

bool under_test(uint8_t unit, uint8_t ch) { return chTest.used && chTest.unit == unit && chTest.ch == ch; }

void test_over() { chTest.used = false; }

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

void check_test() {
    if (!chTest.used) return;
    uint32_t t = millis() - chTest.at;
    if (!chTest.ending && t >= TEST_ON_MS) {
        chTest.ending = true;
        want_switch(chTest.unit, chTest.ch, false, BY_TEST);   // sent again if it doesn't go off
    } else if (chTest.ending && t >= TEST_END_MS) {
        chTest.used = false;
    }
}

// A circuit came on or went off (as reported by its unit; Fault counts as on)
void apply_rules(int i, bool on) {
    const CircuitCfg &c = cfg.c[i];
    for (int j = 0; j < c.n_with; j++) rule_switch(on ? "came on" : "went off", c.name, c.with[j], on);
}

void rules_when_live(int i, uint32_t since) {
    const CircuitCfg &c = cfg.c[i];
    for (int j = 0; j < c.n_off; j++) {
        // Turned on after this one: someone wants both, or has changed their mind
        Unit *u = unit_get(ref_unit(c.off[j]), false);
        uint32_t other = u ? u->onSince[ref_ch(c.off[j]) - 1] : 0;
        if (other && (int32_t)(other - since) > 0) continue;
        rule_switch("came on", c.name, c.off[j], false);
    }
}

void check_timers() {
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
            want_switch(c.unit, c.ch, false, BY_TIMER);
            since = stamp(now - limit + TIMER_RETRY_MS);   // try again later if it's still on
        }
    }
}
