#include "net.h"
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include "board.h"
#include "history.h"
#include <time.h>
#include <esp_app_desc.h>
#include <lwip/sockets.h>

LogOut Log;

static Preferences *store = nullptr;
static char ssid[33] = "";
static char updatePw[33] = "";
static char host[32] = "";
static char hostLocal[40] = "";
static bool otaStarted = false;
static bool wasConnected = false;

static WiFiServer telnet(23);
static WiFiClient client;
static bool authed = false;
static int tries = 0;
static char line[64];
static int len = 0;

size_t LogOut::write(uint8_t c) { return write(&c, 1); }

// Sends what the connection can take now and never waits: client.write() waits up to
// 10 s on a stalled connection, which would freeze the screen.
static bool send_now(const void *buf, size_t n) {
    return send(client.fd(), buf, n, MSG_DONTWAIT) == (ssize_t)n;
}

size_t LogOut::write(const uint8_t *buf, size_t n) {
    Serial.write(buf, n);
    static bool skipping = false;
    if (!authed || !client || !client.connected()) { skipping = false; return n; }
    static const char NOTE[] = "\r\n[some log lines skipped]\r\n";
    if (skipping && !send_now(NOTE, sizeof(NOTE) - 1)) return n;
    skipping = !send_now(buf, n);
    return n;
}

// Searching keeps the radio on, so away from your Wi-Fi it's only done in short bursts:
// for a minute at start-up, after the connection drops and after setup closes, then
// 20 s every 10 minutes. In between the radio rests.
static const uint32_t LOOK_MS = 60000, LOOK_AGAIN_MS = 20000, REST_MS = 10UL * 60 * 1000;
static bool resting = false;
static uint32_t lookFrom = 0, lookFor = LOOK_MS, restFrom = 0;

static void look(uint32_t ms) {
    resting = false;
    lookFrom = millis();
    lookFor = ms;
}

static void start_station(uint32_t ms = LOOK_MS) {
    look(ms);
    WiFi.setHostname(host);
    WiFi.mode(WiFi.getMode() & WIFI_AP ? WIFI_AP_STA : WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(ssid, store->getString("stapass", "").c_str());
}

const char *net_update_password() { return updatePw; }

bool net_set_update_password(const char *p) {
    size_t n = strlen(p);
    if (n < 12 || n > 32 || !store->putString("updatepw", p)) return false;
    strlcpy(updatePw, p, sizeof(updatePw));
    if (otaStarted) ArduinoOTA.setPassword(updatePw);
    return true;
}

// Made at random by each screen the first time, so there's none in the firmware
static void load_update_password() {
    strlcpy(updatePw, store->getString("updatepw", "").c_str(), sizeof(updatePw));
    if (updatePw[0]) return;
    static const char *A = "abcdefghjkmnpqrstuvwxyz23456789";
    char b[17];
    for (int i = 0; i < 16; i++) b[i] = A[esp_random() % 31];
    b[16] = 0;
    if (!net_set_update_password(b)) strlcpy(updatePw, b, sizeof(updatePw));   // not saved: good until a restart
}

void net_begin(Preferences &prefs) {
    store = &prefs;
    load_update_password();
    uint64_t efuse = ESP.getEfuseMac();
    snprintf(host, sizeof(host), "switch-panel-%02x%02x", (uint8_t)(efuse >> 32), (uint8_t)(efuse >> 40));
    snprintf(hostLocal, sizeof(hostLocal), "%s.local", host);
    strlcpy(ssid, prefs.getString("stassid", "").c_str(), sizeof(ssid));
    if (ssid[0]) start_station();
}

static bool paused = false;

void net_pause() {
    if (!ssid[0] || paused) return;
    paused = true;
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    Log.printf("Wi-Fi %s not found: stopped looking while setup is open\n", ssid);
}

void net_resume() {
    if (!paused) return;
    paused = false;
    if (ssid[0]) start_station();
}

bool net_configured() { return ssid[0]; }
const char *net_ssid() { return ssid; }
bool net_connected() { return ssid[0] && WiFi.status() == WL_CONNECTED; }
String net_ip() { return net_connected() ? WiFi.localIP().toString() : String(""); }
const char *net_host() { return hostLocal; }

bool net_set(const char *s, const char *p, char *err, size_t errlen) {
    if (strlen(s) > 32) { snprintf(err, errlen, "The network name is at most 32 characters"); return false; }
    if (strlen(p) > 63) { snprintf(err, errlen, "The password is at most 63 characters"); return false; }
    WiFi.disconnect(false, true);
    strlcpy(ssid, s, sizeof(ssid));
    store->putString("stassid", ssid);
    store->putString("stapass", p);
    if (ssid[0]) {
        paused = false;
        start_station();
        Log.printf("Joining Wi-Fi %s\n", ssid);
    } else {
        WiFi.mode(WiFi.getMode() & WIFI_AP ? WIFI_AP : WIFI_OFF);
        Log.println("Wi-Fi network forgotten");
    }
    return true;
}

void net_scan_start() {
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
    WiFi.scanDelete();
    // Short looks at each channel, so a phone on the setup network isn't dropped
    WiFi.scanNetworks(true, false, false, 120);
}

void net_scan_json(String &out) {
    JsonDocument d;
    int n = WiFi.scanComplete();
    d["state"] = n == WIFI_SCAN_RUNNING ? "scanning" : n < 0 ? "failed" : "done";
    JsonArray nets = d["nets"].to<JsonArray>();
    for (int i = 0; i < n; i++) {   // strongest first
        String s = WiFi.SSID(i);
        bool dup = !s.length();
        for (JsonObject o : nets) if (s == o["ssid"].as<const char *>()) dup = true;   // several access points
        if (dup) continue;
        JsonObject o = nets.add<JsonObject>();
        o["ssid"] = s;
        o["rssi"] = WiFi.RSSI(i);
        o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    }
    serializeJson(d, out);
}

static void start_ota() {
    ArduinoOTA.setHostname(host);
    ArduinoOTA.setPassword(updatePw);
    ArduinoOTA.setRebootOnSuccess(true);
    ArduinoOTA.setTimeout(4000);   // it tries 4 times: rides out about 15 s of bad Wi-Fi, not 4
    ArduinoOTA.onStart([] {
        // The upload blocks the loop for ~20 s: stop the loop watchdog restarting us
        disableLoopWDT();
        board_dark();   // writing flash makes the picture flicker; the restart lights it again
        Log.println("Update over Wi-Fi: starting");
    });
    ArduinoOTA.onEnd([] { Log.println("Update over Wi-Fi: done, restarting"); });
    ArduinoOTA.onError([](ota_error_t e) {
        Log.printf("Update over Wi-Fi failed (%u)\n", e);
        board_wake();
        enableLoopWDT();
    });
    ArduinoOTA.begin();
    telnet.begin();
    telnet.setNoDelay(true);
    otaStarted = true;
}

static void handle_telnet() {
    if (telnet.hasClient()) {
        WiFiClient c = telnet.accept();
        if (client && client.connected()) { c.println("Someone else is connected"); c.stop(); }
        else {
            client = c;
            authed = false;
            tries = 0;
            len = 0;
            client.print("Switch panel. Password: ");
        }
    }
    if (!client || !client.connected()) { authed = false; return; }
    while (client.available()) {
        char ch = client.read();
        if (ch != '\n' && ch != '\r') { if (len < (int)sizeof(line) - 1) line[len++] = ch; continue; }
        if (!len) continue;
        line[len] = 0;
        len = 0;
        if (!authed) {
            if (!strcmp(line, updatePw)) {
                authed = true;
                // The firmware's fingerprint (start of its ELF SHA-256), to check an update went on
                char sha[17];
                esp_app_get_elf_sha256(sha, sizeof(sha));
                client.printf("Logged in. Firmware %s.\r\nThe log follows; type a command and press Enter.\r\n", sha);
            } else if (++tries >= 3) {
                client.println("Wrong password");
                client.stop();
            } else {
                client.print("Wrong password. Password: ");
            }
            continue;
        }
        run_command(line);
    }
}

void net_loop() {
    if (!ssid[0] || paused) return;
    bool up = WiFi.status() == WL_CONNECTED;
    if (up && !wasConnected) {
        Log.printf("Wi-Fi %s joined: %s, %s\n", ssid, WiFi.localIP().toString().c_str(), hostLocal);
        if (!otaStarted) start_ota();
        configTzTime(UK_TZ, "pool.ntp.org", "time.cloudflare.com");   // the time, from the internet
    }
    static uint32_t lastTimeCheck = 0;
    if (up && millis() - lastTimeCheck > 60000) {
        lastTimeCheck = millis();
        time_t t = time(nullptr);
        if (t > 1700000000) hist_set_time((uint32_t)t, "the internet");
    }
    if (!up && wasConnected) {
        Log.printf("Wi-Fi %s lost\n", ssid);
        look(LOOK_MS);   // it reconnects by itself if the network comes back
    }
    wasConnected = up;
    if (up) resting = false;
    else if (!resting && millis() - lookFrom >= lookFor) {
        if (lookFor == LOOK_MS) Log.printf("Wi-Fi %s not found: looking again every 10 minutes\n", ssid);
        resting = true;
        restFrom = millis();
        WiFi.setAutoReconnect(false);
        WiFi.disconnect(false, false);
    } else if (resting && millis() - restFrom >= REST_MS) {
        start_station(LOOK_AGAIN_MS);
    }
    if (!otaStarted) return;
    ArduinoOTA.handle();
    handle_telnet();
}
