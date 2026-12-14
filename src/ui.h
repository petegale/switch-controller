#pragma once

// Build the switch panel with saved settings (brightness 20-100 %, night mode on/off).
void ui_create(int brightness, bool night);

// Update a switch from outside (e.g. a relay board reports its real state).
void ui_set_state(int circuit, bool on);

// Open the settings panel (normally opened with the gear icon).
void ui_open_settings();

// Called by the UI when someone taps a switch. Defined in main.cpp.
void on_switch(int circuit, bool on);

// Called by the UI when brightness or night mode changes, so main.cpp can save them.
void on_settings_changed(int brightness, bool night);
