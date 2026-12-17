#include "web.h"
#include "web_page.h"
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
static const char *URL = "http://192.168.4.1";

const char *web_ssid() { return ssid; }
const char *web_password() { return password; }
const char *web_url() { return URL; }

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
    // Anything else (phones checking for internet, mistyped addresses): go to the page
    server.onNotFound([] {
        server.sendHeader("Location", URL);
        server.send(302, "text/plain", "");
    });
}

bool web_start() {
    if (active) { touch(); return true; }
    WiFi.mode(WIFI_AP);
    if (!WiFi.softAP(ssid, password)) {
        Serial.println("Wi-Fi access point failed to start");
        WiFi.mode(WIFI_OFF);
        return false;
    }
    server.begin();
    active = true;
    touch();
    Serial.printf("Wi-Fi on: %s, password %s, %s\n", ssid, password, URL);
    return true;
}

void web_stop() {
    if (!active) return;
    server.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    active = false;
    Serial.println("Wi-Fi off");
}

bool web_loop() {
    if (!active) return false;
    server.handleClient();
    return millis() - lastUse > IDLE_MS;
}
