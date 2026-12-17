#pragma once
#include <stddef.h>

// What a switch shows
enum CircuitState {
    CS_OFF,
    CS_ON,
    CS_FAULT,       // switched on but the output isn't live: red, still tappable
    CS_OFF_FAULT,   // switched off after a fault: off, with the FAULT tag until it next comes on fine
    CS_NOSIGNAL,    // switch unit not heard: greyed out, can't be tapped
    CS_DUPLICATE,   // two devices report this unit's ID: greyed out, can't be tapped
};

// Build the switch panel from the layout in cfg, with saved settings
// (brightness 20-100 %, night mode on/off).
void ui_create(int brightness, bool night);

// Rebuild the switches after the layout changes. Every circuit starts as CS_OFF:
// call ui_set_state for each afterwards.
void ui_rebuild();

// Show a circuit's state (index into cfg.c).
void ui_set_state(int circuit, CircuitState st);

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
void units_summary(char *buf, size_t len);
