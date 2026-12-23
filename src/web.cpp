#include "web.h"
#include "net.h"
#include "web_page.h"
#include "history.h"
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <esp_random.h>

static WebServer server(80);
static bool active = false;
static uint32_t lastUse = 0;
static bool awaiting = false;   // no phone has the page yet, or it has just been sent again
static bool loaded = false;
static const uint32_t IDLE_MS = 15UL * 60 * 1000;

static char ssid[33];
static char password[12];
// The page is at an address only the screen shows: http://<screen>/<8 random letters>. That keeps
// out others on the same Wi-Fi, and websites open on the phone, without a login. The letters
// never change, so the page can be bookmarked.
static char path[10];
static char apUrl[40], homeUrl[40];
static bool onHome = false;   // serving on your own Wi-Fi rather than the setup network

const char *web_ssid() { return ssid; }
const char *web_password() { return password; }
const char *web_url() { return onHome ? homeUrl : apUrl; }
bool web_on_home() { return active && onHome; }

static void touch() { lastUse = millis(); }

static void send_error(int code, const char *err) {
    JsonDocument d;
    d["error"] = err;
    String out;
    serializeJson(d, out);
    server.send(code, "application/json", out);
}

// 8 random letters and digits, made once and kept. No look-alikes (l, 1, o, 0, i).
static String kept_code(Preferences &prefs, const char *key) {
    String code = prefs.getString(key, "");
    if (code.length() == 8) return code;
    static const char *A = "abcdefghjkmnpqrstuvwxyz23456789";
    char b[9];
    for (int i = 0; i < 8; i++) b[i] = A[esp_random() % 31];
    b[8] = 0;
    prefs.putString(key, b);
    return b;
}

void web_init(Preferences &prefs) {
    // "Switch panel 1A2B": the last 4 hex digits of this board's MAC
    uint64_t efuse = ESP.getEfuseMac();
    snprintf(ssid, sizeof(ssid), "Switch panel %02X%02X", (uint8_t)(efuse >> 32), (uint8_t)(efuse >> 40));

    strlcpy(password, kept_code(prefs, "wifipw").c_str(), sizeof(password));
    snprintf(path, sizeof(path), "/%s", kept_code(prefs, "webpath").c_str());
    snprintf(apUrl, sizeof(apUrl), "http://192.168.4.1%s", path);
    const String at = path;

    server.on(at, HTTP_GET, [] {
        touch();
        server.sendHeader("Cache-Control", "no-store");
        server.sendHeader("Referrer-Policy", "no-referrer");
        server.send(200, "text/html; charset=utf-8", WEB_PAGE);
        awaiting = true;
    });
    server.on(at + "/api/state", HTTP_GET, [] {
        // Not counted as use: an open page polls this, and would keep Wi-Fi on for ever
        String out;
        if (awaiting) { awaiting = false; loaded = true; }   // the page arrived and is running
        panel_state_json(out);
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "application/json", out);
    });
    server.on(at + "/api/config", HTTP_POST, [] {
        touch();
        char err[128];
        if (panel_apply_config(server.arg("plain"), err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    server.on(at + "/api/sense", HTTP_POST, [] {
        touch();
        JsonDocument d;
        if (deserializeJson(d, server.arg("plain"))) { send_error(400, "Bad request"); return; }
        char err[96];
        if (panel_set_sensing(d["unit"] | -1, d["mask"] | -1, err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    server.on(at + "/api/test", HTTP_POST, [] {
        touch();
        JsonDocument d;
        if (deserializeJson(d, server.arg("plain"))) { send_error(400, "Bad request"); return; }
        char err[96];
        if (panel_test_channel(d["unit"] | -1, d["ch"] | -1, err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    // Sent while someone is typing or tapping on the page, so setup doesn't close on them
    server.on(at + "/api/alive", HTTP_POST, [] {
        touch();
        server.send(200, "application/json", "{\"ok\":true}");
    });
    // Wi-Fi networks in range: POST starts looking, GET says how it's going
    server.on(at + "/api/scan", HTTP_POST, [] {
        touch();
        net_scan_start();
        server.send(200, "application/json", "{\"ok\":true}");
    });
    server.on(at + "/api/scan", HTTP_GET, [] {
        String out;
        net_scan_json(out);
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "application/json", out);
    });
    server.on(at + "/api/bmv", HTTP_POST, [] {
        touch();
        JsonDocument d;
        if (deserializeJson(d, server.arg("plain"))) { send_error(400, "Bad request"); return; }
        char err[96] = "";
        bool ok = true;
        if (d["key"].is<const char *>()) ok = panel_set_bmv_key(d["key"] | "", err, sizeof(err));
        if (ok && d["show"].is<int>()) ok = panel_set_bmv_show(d["show"] | -1, err, sizeof(err));
        if (ok && d["test"].is<bool>()) panel_set_test(d["test"] | false);
        if (ok) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    server.on(at + "/api/time", HTTP_POST, [] {
        JsonDocument d;
        if (!deserializeJson(d, server.arg("plain")) && d["t"].is<uint32_t>()) hist_set_time(d["t"].as<uint32_t>(), "the setup page");
        server.send(200, "application/json", "{\"ok\":true}");
    });
    server.on(at + "/api/wifi", HTTP_POST, [] {
        touch();
        JsonDocument d;
        if (deserializeJson(d, server.arg("plain"))) { send_error(400, "Bad request"); return; }
        char err[96];
        if (net_set(d["ssid"] | "", d["pass"] | "", err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    // Anything else: say where the page is, but not its address
    server.onNotFound([] {
        server.send(404, "text/html; charset=utf-8", "<!doctype html><meta name=viewport content='width=device-width'>"
            "<title>Switch panel</title><p style='font:18px sans-serif;margin:2em'>To open the setup page, scan the QR code on the screen, "
            "or type the full address shown under it.");
    });
}

bool web_start() {
    if (active) { touch(); return true; }
    awaiting = true;   // also counts a page left open from last time
    loaded = false;
    // On your own Wi-Fi: serve the page there, no setup network needed
    if (net_connected()) {
        snprintf(homeUrl, sizeof(homeUrl), "http://%s%s", net_ip().c_str(), path);
        onHome = true;
        server.begin();
        active = true;
        touch();
        Log.printf("Setup page on %s, %s\n", net_ssid(), net_ip().c_str());
        return true;
    }
    onHome = false;
    // Your Wi-Fi is saved but not in range: stop looking while the setup network is on
    net_pause();
    WiFi.mode(net_configured() ? WIFI_AP_STA : WIFI_AP);
    if (!WiFi.softAP(ssid, password)) {
        Log.println("Wi-Fi access point failed to start");
        WiFi.mode(net_configured() ? WIFI_STA : WIFI_OFF);
        net_resume();
        return false;
    }
    server.begin();
    active = true;
    touch();
    Log.printf("Wi-Fi on: %s\n", ssid);   // not the password or the page's address
    return true;
}

void web_stop() {
    if (!active) return;
    server.stop();
    if (onHome) {
        onHome = false;
        active = false;
        Log.println("Setup page off");
        return;
    }
    WiFi.softAPdisconnect(true);
    WiFi.mode(net_configured() ? WIFI_STA : WIFI_OFF);
    active = false;
    Log.println("Setup network off");
    net_resume();   // look for your Wi-Fi again
}

bool web_page_loaded() {
    bool l = loaded;
    loaded = false;
    return l;
}

bool web_loop() {
    if (!active) return false;
    server.handleClient();
    return millis() - lastUse > IDLE_MS;
}
