#pragma once
#include <Arduino.h>
#include <Preferences.h>

// Joining your own Wi-Fi (home or boat), for development while the screen is on 12 V:
//  - firmware updates over Wi-Fi (espota, port 3232), password protected
//  - the log and commands over Wi-Fi (telnet port 23), with a password of its own
// Each screen makes its own update password at random and keeps it in flash, so none is in the
// firmware. The log's password is made from it, one way: telnet isn't encrypted, so anyone who
// sees that one still can't send an update. Type "password" in the USB console to see both, or
// "password <new one>" to change them.
// The screen is found as switch-panel-XXXX.local, XXXX as in its setup network's name.
// Nothing here runs unless a Wi-Fi network has been saved on the setup page.

static const char *UK_TZ = "GMT0BST,M3.5.0/1,M10.5.0";   // UK time with summer time

void net_begin(Preferences &prefs);
void net_loop();
const char *net_update_password();
const char *net_log_password();                  // for telnet
bool net_set_update_password(const char *p);     // 12 to 32 characters; false if not, or not saved
bool net_configured();                           // a network is saved
bool net_set(const char *ssid, const char *pass, char *err, size_t errlen);   // a second later; "" ssid forgets it
const char *net_ssid();
bool net_connected();
String net_ip();
const char *net_host();                          // e.g. "switch-panel-4848.local"
void net_scan_start();                           // look for networks in range, in the background
void net_scan_json(String &out);                 // {"state":"scanning"|"done"|"failed","nets":[{"ssid","rssi","open"}]}
// While the setup network is on and your Wi-Fi isn't in range (say, on the boat),
// stop looking for it: the search makes the setup network drop out.
void net_pause();
void net_resume();

// Log: goes to USB and, once logged in, over Wi-Fi. Use in place of Serial.print*.
class LogOut : public Print {
public:
    size_t write(uint8_t c) override;
    size_t write(const uint8_t *buf, size_t n) override;
};
extern LogOut Log;

// Defined in main.cpp: one command line, from USB or Wi-Fi
void run_command(const char *line, bool usb);
