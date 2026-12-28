#pragma once
#include <Arduino.h>
#include <N2kMessages.h>
#include <Preferences.h>
#include "n2k_twai.h"
#include "panel_config.h"
#include "ui.h"

// The switch units heard on the network, and the state of each circuit on the screen.

extern tNMEA2000_twai NMEA2000;   // in main.cpp
extern Preferences prefs;         // in main.cpp

// After a tap, ignore status for that circuit this long, so a status message
// sent before the relay switched doesn't flick the button back.
static const uint32_t TAP_HOLD_MS = 1500;

// A unit not heard for this long shows its circuits as No signal. Units report
// every 2 s. Also how long after start-up before unheard units count as missing.
static const uint32_t NOSIGNAL_MS = 10000;

// A time to measure from later, where 0 means "not set". Never in the future: a stamp even
// 1 ms ahead makes "how long ago" come out as 49 days.
inline uint32_t stamp(uint32_t t) { return t ? t : 0xFFFFFFFF; }

static const int MAX_UNITS = 16;
static const int MAX_CH = 28;

struct Unit {
    bool used;
    uint8_t id, addr;
    uint32_t lastSeen;           // last 127501, 0 = never
    bool known;                  // a status has been received
    uint32_t avail, on, fault;   // bit 0 = channel 1
    bool settingsKnown;
    bool jumper;                 // its sense-off jumper is fitted, so it can't show a fault
    bool unsensed;               // firmware 0.5.0 or older, with some channels set not to be sensed
    uint8_t alarmUnit, alarmCh;  // the fault alarm it uses; channel 0 = its firmware has none
    uint32_t lastAsk;
    uint32_t onSince[MAX_CH];    // when each channel came on, for timers (0 = off)
    uint32_t sawOn;              // channels seen coming on (else already on when first heard, so onSince is a guess)
    uint32_t okSince[MAX_CH];    // when each was first reported on and not in fault, this time on
    uint32_t toConfirm;          // channels that came on, but aren't known to have power yet (confirm_on)
    struct Src { uint8_t addr; uint32_t first, last; } src[2];   // the last two addresses heard from
    uint32_t dupUntil;           // two devices are using this ID: don't trust its reports till then
    uint8_t reason[8];           // fault reason per channel (FR_*), from the unit's fault report
    uint32_t reasonAt;           // when that report was heard
};
// Kept in the large memory, as the fast internal memory is short: Wi-Fi and the setup page need it
struct UnitList {
    Unit *list = nullptr;
    Unit *begin() const { return list; }
    Unit *end() const { return list ? list + MAX_UNITS : list; }
    Unit &operator[](int i) const { return list[i]; }
};
extern UnitList units;
void units_begin();   // first thing in setup()

Unit *unit_get(uint8_t id, bool create);   // nullptr if it's not known and create is false, or there's no room
bool unit_live(const Unit *u);             // heard lately
bool unit_dup(const Unit *u);              // two units with this ID
bool board_lost(const Unit *u, int ch);
bool is_alarm(int unit, int ch);           // the relay used as the fault alarm
uint32_t unit_channels(const Unit *u);     // a bit for each channel it has
int highest_channel(uint32_t mask);

// For each circuit on the screen
extern uint32_t tappedAt[MAX_CIRCUITS];
extern bool faultLatched[MAX_CIRCUITS];
extern uint8_t faultWhy[MAX_CIRCUITS];     // the last fault's reason, for the detail card
extern uint32_t faultAt[MAX_CIRCUITS];     // when it was first seen
extern uint32_t resetAt[MAX_CIRCUITS];     // reset while still on: forget the fault once it's off
CircuitState shown_state(int circuit);
void refresh_states();                     // update every button, then the alerts

// Messages
void on_status(const tN2kMsg &msg);
void on_settings(const tN2kMsg &msg);
void send_settings_msg(uint8_t dest, uint8_t type, uint8_t instance, uint8_t value, uint8_t value2 = 0xFF, uint16_t count = 0xFFFF);
void ask_settings();                       // ask units for their settings, if they haven't said
