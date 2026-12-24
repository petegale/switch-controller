// The real n2k_twai.cpp on a pretend controller: hardware keeps retrying one frame until acknowledged
#include <Arduino.h>
#include <deque>
#include <vector>
#include "driver/twai.h"
#define private public
#define protected public
#include <NMEA2000.h>
#include "n2k_twai.h"
static uint32_t T = 5000;
extern "C" uint32_t millis() { return T; }
extern "C" void delay(uint32_t) {}
HWSerial Serial;
#ifdef SCREEN
#include "net.h"
LogOut Log;
size_t LogOut::write(uint8_t) { return 1; }
size_t LogOut::write(const uint8_t *, size_t n) { return n; }
#endif
int DEV = 0;
EXP void host_log(int, const char *) {}
struct F {
    uint32_t id, at;
};
static std::deque<F> q;
static bool hw = false;
static F cur;
static bool plugged = true;
static twai_state_t st = TWAI_STATE_STOPPED;
static int tec = 0, stops = 0;
static std::vector<F> out;
static uint32_t outAt = 0, worst = 0;
static bool acked = false;
esp_err_t twai_read_alerts(uint32_t *a, int) {
    *a = acked ? TWAI_ALERT_TX_SUCCESS : 0;
    bool had = acked;
    acked = false;
    return had ? 0 : -1;
}
static void step() {
    if (st != TWAI_STATE_RUNNING) return;
    if (!hw && !q.empty()) {
        cur = q.front();
        q.pop_front();
        hw = true;
    }
    if (hw) {
        if (plugged) {
            worst = max(worst, T - cur.at);
            out.push_back(cur);
            acked = true;
            hw = false;
            if (tec) tec--;
        } else if (tec < 128)
            tec += 8;
    }
}
esp_err_t twai_driver_install(void *, void *, void *) { return 0; }
esp_err_t twai_driver_uninstall() { return 0; }
esp_err_t twai_start() {
    if (st != TWAI_STATE_STOPPED) return -1;
    st = TWAI_STATE_RUNNING;
    return 0;
}
esp_err_t twai_stop() {
    if (st != TWAI_STATE_RUNNING) return -1;
    st = TWAI_STATE_STOPPED;
    q.clear();
    hw = false;
    stops++;
    return 0;
}
esp_err_t twai_get_status_info(twai_status_info_t *s) {
    *s = {st, (uint32_t)q.size() + hw, 0, (uint32_t)tec};
    return 0;
}
esp_err_t twai_clear_transmit_queue() {
    q.clear();
    return 0;
}
esp_err_t twai_transmit(const twai_message_t *m, int) {
    if (q.size() >= 40) return -1;
    q.push_back({m->identifier, T});
    return 0;
}
esp_err_t twai_receive(twai_message_t *, int) { return -1; }
esp_err_t twai_initiate_recovery() {
    st = TWAI_STATE_STOPPED;
    tec = 0;
    return 0;
}
int main() {
    tNMEA2000_twai n(1, 2);
    n.SetMode(tNMEA2000::N2km_ListenAndNode, 22);
    n.EnableForward(false);
    while (!n.IsOpen()) {
        n.Open();
        T++;
    }
    unsigned char b[8] = {};
    int bad = 0;
    auto run = [&](uint32_t ms, bool status) {
        for (uint32_t e = T + ms; T < e; T++) {
            if (status && T % 2000 == 0) n.CANSendFrame(100, 8, b);
            step();
            n.checkBus();
        }
    };
    auto ck = [&](bool ok, const char *s, uint32_t x) {
        printf("%s  %s: %u\n", ok ? "PASS" : "FAIL", s, x);
        bad += !ok;
    };
    run(1000, false);
    out.clear();
    run(60000, true);
    ck(stops == 0 && out.size() == 30, "normal minute: every frame sent, no restarts", out.size());
    for (int k = 0; k < 200; k++) {
        plugged = false;
        run(rand() % 40, false);
        n.CANSendFrame(7, 8, b);
        run(3000 + rand() % 60000, rand() % 2);
        out.clear();
        plugged = true;
        run(5000, true);
        for (F f : out)
            if (f.id == 7) bad++;
        if (out.size() < 2) bad++;
    }
    ck(!bad, "200 unplugs: taps that came out later, or sending not resumed", bad);
    ck(worst <= 2100, "oldest frame ever delivered (ms)", worst);
    stops = 0;
    run(60000, true);
    ck(!stops, "plugged in again: no more restarts", stops);
    ck(!n.alone(), "others on the network: not alone", n.alone());
    plugged = false;
    uint32_t t0 = T;
    while (!n.alone() && T - t0 < 20000) run(100, true);
    ck(n.alone() && n.busOk() && T - t0 <= 8000, "cable unplugged: noticed after (ms)", T - t0);
    plugged = true;
    out.clear();
    t0 = T;
    while (n.alone() && T - t0 < 20000) run(100, true);
    ck(!n.alone() && T - t0 <= 4000, "plugged back in: noticed after (ms)", T - t0);
    run(100, true);
    int claims = 0;
    for (F f : out) claims += ((f.id >> 8) & 0x3FF00) == 0xEE00;
    ck(claims == 1, "address claimed again, once", claims);
    st = TWAI_STATE_BUS_OFF;
    run(50, true);
    ck(n.alone(), "bus fault: shown", n.alone());
    out.clear();
    run(5000, true);
    claims = 0;
    for (F f : out) claims += ((f.id >> 8) & 0x3FF00) == 0xEE00;
    ck(claims == 1 && !n.alone(), "and the address claimed again after it", claims);
    return bad;
}
