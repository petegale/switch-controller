#pragma once
#include <stddef.h>
#include <stdint.h>

// What a switch shows
enum CircuitState {
    CS_OFF,
    CS_ON,
    CS_FAULT,       // switched on but the output isn't live: red, still tappable
    CS_OFF_FAULT,   // switched off after a fault: off, with the FAULT tag until it next comes on fine
    CS_NOSIGNAL,    // switch unit not heard: greyed out, can't be tapped
    CS_DUPLICATE,   // two devices report this unit's ID: greyed out, can't be tapped
    CS_BYPASS,      // switched off but the output is live (bypass fuse, stuck relay): on, BYPASS tag
};

// Build the switch panel from the layout in cfg, with saved settings
// (brightness 20-100 %, night mode on/off).
void ui_create(int brightness, bool night);

// Rebuild the switches after the layout changes. Every circuit starts as CS_OFF:
// call ui_set_state for each afterwards.
void ui_rebuild();

// Show a circuit's state (index into cfg.c).
void ui_set_state(int circuit, CircuitState st);

// A warning in the header bar (a unit with no signal, a lost layout); "" for none.
// While one shows, it takes the place of the battery reading.
void ui_set_alert(const char *text);

// Battery reading in the header bar, such as "14.4V +2.1A"; "" for none.
void ui_set_battery(const char *text);

// "TEST DATA" in the header bar while made-up readings show.
void ui_set_test_data(bool on);

// Show a page: 0 switches, 1 battery, 2 tanks.
void ui_go_page(int page);

// Call twice a second (live values on the pages, return to the switches when idle).
void ui_tick();

// Open the settings panel (normally opened with the gear icon).
void ui_open_settings();

// Close the circuit setup panel, if open (e.g. Wi-Fi timed out).
void ui_close_setup();

// ---- Defined in main.cpp, called by the UI ----

// Someone tapped a switch (after confirming, if the circuit asks for it).
void on_switch(int circuit, bool on);

// Brightness or night mode changed, so main.cpp can save them.
void on_settings_changed(int brightness, bool night);

// The circuit setup panel opened or closed: turn Wi-Fi on or off.
// on_setup_open returns false if Wi-Fi couldn't start.
bool on_setup_open();
void on_setup_close();

// For the setup panel: Wi-Fi details and a line per switch unit heard.
const char *setup_ssid();
const char *setup_password();
const char *setup_url();
const char *setup_home_wifi();   // your Wi-Fi's name if the page is served on it, else nullptr
void units_summary(char *buf, size_t len);

// The text for a circuit's detail card (press and hold a switch).
void circuit_detail(int circuit, char *buf, size_t len);

// For the telnet "swipetest" and "pagetest" commands
void ui_go_page_now(int page);
int ui_current_page();

// The sunset timer on a circuit's detail card (circuits with sun_timer set up)
struct SunTimerView {
    bool ready;                  // the time and a position are known
    bool armed;                  // set: runs every night until cancelled
    bool use_on, use_off;        // switch on before sunset, off after sunrise
    int before, after;           // minutes before sunset, after sunrise
    uint32_t next_on, next_off;  // UTC seconds of the next of each (when ready)
};
bool sun_timer_get(int circuit, SunTimerView &v);   // false if the circuit has no sunset timer
void sun_timer_set(int circuit, const SunTimerView &v);
bool sun_timer_armed(int circuit);                  // set and the circuit still has the timer
