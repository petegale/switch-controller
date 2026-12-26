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
bool web_page_loaded();              // true once each time a phone loads the page
const char *web_ssid();
const char *web_password();
const char *web_url();
bool web_on_home();                  // the page is on your own Wi-Fi, not the setup network

// ---- Defined in main.cpp, used by the page ----
void panel_state_json(String &out);   // layout and switch units, as JSON
// rev: the layout's number (from panel_state_json) that this one was made from. If it has
// changed since, nothing is saved and old is set.
bool panel_apply_config(const String &json, uint32_t rev, bool &old, char *err, size_t errlen);
bool panel_test_channel(int unit, int ch, char *err, size_t errlen);   // on for 3 seconds
bool panel_set_sensing(int unit, int mask, char *err, size_t errlen);
bool panel_set_alarm(int unit, int ch, char *err, size_t errlen);   // the fault alarm. Channel 9 = the units' buzzers
bool panel_set_bmv_key(const char *key, char *err, size_t errlen);   // "" turns it off
enum { SHOW_SOC = 1, SHOW_V = 2, SHOW_A = 4, SHOW_W = 8, SHOW_TTG = 16, SHOW_ALL = 31 };
bool panel_set_bmv_show(int bits, char *err, size_t errlen);         // header items
void panel_set_auto_night(bool on);                                   // night mode when it gets dark
void panel_set_test(bool on);                                         // made-up readings
