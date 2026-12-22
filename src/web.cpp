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
static const uint32_t IDLE_MS = 15UL * 60 * 1000;

static char ssid[33];
static char password[12];
static const char *AP_URL = "http://192.168.4.1";
static char homeUrl[40];
static bool onHome = false;   // serving on your own Wi-Fi rather than the setup network
#define URL web_url()

const char *web_ssid() { return ssid; }
const char *web_password() { return password; }
const char *web_url() { return onHome ? homeUrl : AP_URL; }
bool web_on_home() { return active && onHome; }

static void touch() { lastUse = millis(); }

static void send_error(int code, const char *err) {
    JsonDocument d;
    d["error"] = err;
    String out;
    serializeJson(d, out);
    server.send(code, "application/json", out);
}

void web_init(Preferences &prefs) {
    // "Switch panel 1A2B": the last 4 hex digits of this board's MAC
    uint64_t efuse = ESP.getEfuseMac();
    snprintf(ssid, sizeof(ssid), "Switch panel %02X%02X", (uint8_t)(efuse >> 32), (uint8_t)(efuse >> 40));

    // A random password, made once and kept. No look-alike letters (l, 1, o, 0, i).
    String pw = prefs.getString("wifipw", "");
    if (pw.length() != 8) {
        static const char *A = "abcdefghjkmnpqrstuvwxyz23456789";
        char b[9];
        for (int i = 0; i < 8; i++) b[i] = A[esp_random() % 31];
        b[8] = 0;
        prefs.putString("wifipw", b);
        pw = b;
    }
    strlcpy(password, pw.c_str(), sizeof(password));

    server.on("/", HTTP_GET, [] {
        touch();
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "text/html; charset=utf-8", WEB_PAGE);
    });
    server.on("/api/state", HTTP_GET, [] {
        // Not counted as use: an open page polls this, and would keep Wi-Fi on for ever
        String out;
        panel_state_json(out);
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "application/json", out);
    });
    server.on("/api/config", HTTP_POST, [] {
        touch();
        char err[128];
        if (panel_apply_config(server.arg("plain"), err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    server.on("/api/sense", HTTP_POST, [] {
        touch();
        JsonDocument d;
        if (deserializeJson(d, server.arg("plain"))) { send_error(400, "Bad request"); return; }
        char err[96];
        if (panel_set_sensing(d["unit"] | -1, d["mask"] | -1, err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    server.on("/api/test", HTTP_POST, [] {
        touch();
        JsonDocument d;
        if (deserializeJson(d, server.arg("plain"))) { send_error(400, "Bad request"); return; }
        char err[96];
        if (panel_test_channel(d["unit"] | -1, d["ch"] | -1, err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    // Sent while someone is typing or tapping on the page, so setup doesn't close on them
    server.on("/api/alive", HTTP_POST, [] {
        touch();
        server.send(200, "application/json", "{\"ok\":true}");
    });
    // Wi-Fi networks in range: POST starts looking, GET says how it's going
    server.on("/api/scan", HTTP_POST, [] {
        touch();
        net_scan_start();
        server.send(200, "application/json", "{\"ok\":true}");
    });
    server.on("/api/scan", HTTP_GET, [] {
        String out;
        net_scan_json(out);
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "application/json", out);
    });
    server.on("/api/bmv", HTTP_POST, [] {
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
    server.on("/api/time", HTTP_POST, [] {
        JsonDocument d;
        if (!deserializeJson(d, server.arg("plain")) && d["t"].is<uint32_t>()) hist_set_time(d["t"].as<uint32_t>(), "the setup page");
        server.send(200, "application/json", "{\"ok\":true}");
    });
    server.on("/api/wifi", HTTP_POST, [] {
        touch();
        JsonDocument d;
        if (deserializeJson(d, server.arg("plain"))) { send_error(400, "Bad request"); return; }
        char err[96];
        if (net_set(d["ssid"] | "", d["pass"] | "", err, sizeof(err))) server.send(200, "application/json", "{\"ok\":true}");
        else send_error(400, err);
    });
    // Anything else (phones checking for internet, mistyped addresses): go to the page
    server.onNotFound([] {
        server.sendHeader("Location", URL);
        server.send(302, "text/plain", "");
    });
}

bool web_start() {
    if (active) { touch(); return true; }
    // On your own Wi-Fi: serve the page there, no setup network needed
    if (net_connected()) {
        snprintf(homeUrl, sizeof(homeUrl), "http://%s", net_ip().c_str());
        onHome = true;
        server.begin();
        active = true;
        touch();
        Log.printf("Setup page on %s: %s\n", net_ssid(), homeUrl);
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
    Log.printf("Wi-Fi on: %s, password %s, %s\n", ssid, password, URL);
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

bool web_loop() {
    if (!active) return false;
    server.handleClient();
    return millis() - lastUse > IDLE_MS;
}
