#pragma once
#include <stddef.h>
#include <stdint.h>

// What a switch shows
enum CircuitState {
    CS_OFF,
    CS_ON,
    CS_FAULT,       // switched on but the output isn't live: red, still tappable
    CS_OFF_FAULT,   // switched off after a fault: off, with the FAULT tag until it next comes on fine
    CS_NOSIGNAL,    // switch unit not heard: red outline with no words (an alert says why), can't be tapped
    CS_DUPLICATE,   // two devices report this unit's ID: the same
    CS_BYPASS,      // switched off but the output is live (bypass fuse, stuck relay): on, BYPASS tag
    CS_NOCHANNEL,   // the unit is there but hasn't got this channel: red outline with a tag, can't be tapped
};

// The screen's colours. Saved as a number, so keep the order.
enum ScreenMode { MODE_LIGHT, MODE_DARK, MODE_NIGHT };   // night: all red, to keep night vision

// Build the switch panel from the layout in cfg, with saved settings (brightness 20-100 %).
void ui_create(int brightness, ScreenMode mode);

// Change the colours. False if it can't just now (a chart is open, or a page is being swiped): try again.
bool ui_set_mode(ScreenMode mode);

// Rebuild the switches after the layout changes. Every circuit starts as CS_OFF:
// call ui_set_state for each afterwards.
void ui_rebuild();

// Show a circuit's state (index into cfg.c).
void ui_set_state(int circuit, CircuitState st);

// Everything wrong at the moment, most serious first. A triangle in the header counts the new ones,
// and a tap on it lists them. It takes the colour of the
// most serious one not dismissed.
struct AlertInfo {
    char what[96];    // "No signal from unit 2"
    char todo[56];    // "Check its power and NMEA 2000 cable."
    bool seen;        // dismissed
    bool minor;       // orange: everything works, but worth knowing. Otherwise red.
};
static const int MAX_ALERTS = 8;
// words: a new alert, shown in the header in place of the battery reading; "" for none
void ui_set_alerts(const AlertInfo *a, int n, const char *words);

// Battery reading in the header bar, such as "14.4V +2.1A"; "" for none.
void ui_set_battery(const char *text);

// Show a page: 0 switches, 1 battery, 2 tanks.
void ui_go_page(int page);

// Call twice a second (live values on the pages, return to the switches when idle).
void ui_tick();

// Open the settings panel (normally opened with the gear icon).
void ui_open_settings();

// Close the circuit setup panel, if open (e.g. Wi-Fi timed out).
void ui_close_setup();

// ---- Defined in main.cpp, called by the UI ----

// "Dismiss all" on the alerts card: every alert showing has been seen.
void on_alerts_dismissed();

// Someone tapped a switch (after confirming, if the circuit asks for it).
void on_switch(int circuit, bool on);

// Someone changed the brightness or the colours, so main.cpp can save them.
void on_settings_changed(int brightness, ScreenMode mode);

// The circuit setup panel opened or closed: turn Wi-Fi on or off.
// on_setup_open returns false if Wi-Fi couldn't start.
bool on_setup_open();
void on_setup_close();

// A phone has loaded the setup page: say to keep the panel open instead of showing the codes.
void ui_setup_loaded();

// For the setup panel: Wi-Fi details.
const char *setup_ssid();
const char *setup_password();
const char *setup_url();
const char *setup_home_wifi();   // your Wi-Fi's name if the page is served on it, else nullptr

// What a circuit's detail card says (press and hold a switch), most important first.
struct CircuitDetail {
    char state[64];    // "On for 5 min", "Lost power 3 min ago"
    bool problem;      // show the state in red, and where the circuit is
    char text[160];    // what to check, or when it switches off
    char where[32];    // "Unit 2, channel 3"
};
void circuit_detail(int circuit, CircuitDetail &d);

// Resetting a fault from the detail card
enum FaultReset {
    FAULT_NONE,         // nothing to reset
    FAULT_CLEAR,        // off, still marked: just clear the mark
    FAULT_SWITCH_OFF,   // on with no output: switch it off, then clear
};
FaultReset fault_reset_kind(int circuit);
void fault_reset(int circuit);

// For the telnet "swipetest" and "pagetest" commands
void ui_go_page_now(int page);
int ui_current_page();

// Circuits set up to turn off after sunrise. "Leave it on", on the detail card, stops that until
// the circuit is next switched off.
bool sun_can_keep(int circuit);             // it's on, and would go off
void sun_keep(int circuit);
uint32_t sun_goes_off(int circuit);         // when it will go off, also if it follows one that will; 0 if it won't
