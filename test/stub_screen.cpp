#include <string>
#include <Arduino.h>
#include "ui.h"
#include "net.h"
#include "web.h"
#include "bmv.h"
#include "history.h"
#include "board.h"
#include "pages.h"
LogOut Log;
size_t LogOut::write(uint8_t) { return 1; }
size_t LogOut::write(const uint8_t *, size_t n) { return n; }
void lv_timer_handler() {}
static int mode_ = -1, busy_ = 0;
EXP int sc_mode() { return mode_; }
EXP void sc_busy(int b) { busy_ = b; }
EXP void sc_pick(int m) { mode_ = m; on_settings_changed(100, (ScreenMode)m); }   // tapped in the settings
void ui_create(int, ScreenMode m) { mode_ = m; }
bool ui_set_mode(ScreenMode m) { if (busy_) return false; mode_ = m; return true; }
void ui_rebuild() {}
void ui_set_state(int i, CircuitState s) { host_ui(DEV, i, s); }
void ui_set_alerts(const AlertInfo *a, int n, const char *w) {
    std::string x;
    for (int i = 0; i < n; i++) x += std::string(i ? ";" : "") + (a[i].seen ? "~" : a[i].minor ? "?" : "!") + a[i].what;
    host_alert(DEV, x.c_str());
    host_words(DEV, w);
}
void ui_set_battery(const char *) {}
void ui_go_page(int) {}
void ui_tick() {}
void ui_close_setup() {}
void ui_go_page_now(int) {}
int ui_current_page() { return 0; }
void net_begin(Preferences &) {}
void net_loop() {}
const char *net_ssid() { return ""; }
bool net_connected() { return false; }
String net_ip() { return ""; }
const char *net_host() { return ""; }
void web_init(Preferences &) {}
bool web_start() { return true; }
void web_stop() {}
bool web_loop() { return false; }
const char *web_ssid() { return ""; }
const char *web_password() { return ""; }
const char *web_url() { return ""; }
bool web_on_home() { return false; }
void bmv_begin(const char *) {}
bool bmv_set_key(const char *) { return true; }
void bmv_pause(bool) {}
bool bmv_configured() { return false; }
const char *bmv_alarm_name(uint16_t a) {
    return a & BMV_ALARM_LOW_V ? "low voltage" : a & BMV_ALARM_LOW_SOC ? "low state of charge" : "other";
}
bool bmv_reading(float &, float &, uint32_t &) { return false; }
bool bmv_data(BmvData &d, uint32_t &) {
    int a = host_bmv(DEV);
    if (a < 0) return false;
    d.alarm = a;
    return true;
}
void bmv_inject(const BmvData &) {}
void hist_begin() {}
void hist_set_time(uint32_t, const char *) {}
void hist_bus_time(uint32_t) {}
uint32_t hist_now() { return host_epoch(); }
void hist_sample(int, float) {}
void hist_loop() {}
int hist_tank_slot(uint8_t, uint8_t) { return 0; }
void hist_demo(bool) {}
void board_init() {}
void board_check_sleep(uint32_t) {}
void board_wake() { host_wake(DEV); }
void board_perf_reset() {}
void board_perf_report() {}
uint32_t board_rtc_read() { return 0; }
int board_rtc_stopped() { return host_rtc(DEV); }

const char *net_update_password() { return ""; }
const char *net_log_password() { return ""; }
bool net_set_update_password(const char *) { return true; }
bool web_page_loaded() { return false; }
void ui_setup_loaded() {}
