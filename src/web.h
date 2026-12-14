#pragma once
#include <Arduino.h>
#include <Preferences.h>

// Wi-Fi access point and the circuit setup web page. Wi-Fi is only on while the
// setup panel is open on the screen, and turns itself off after 15 minutes
// without a request from the page.

void web_init(Preferences &prefs);   // network name and saved password; call once
bool web_start();                    // Wi-Fi on, page served
void web_stop();                     // Wi-Fi off
bool web_loop();                     // call often; true once it's been idle too long
const char *web_ssid();
const char *web_password();
const char *web_url();

// ---- Defined in main.cpp, used by the page ----
void panel_state_json(String &out);   // layout and switch units, as JSON
bool panel_apply_config(const String &json, char *err, size_t errlen);
bool panel_set_sensing(int unit, int mask, char *err, size_t errlen);
