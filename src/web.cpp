#include "web.h"
#include "net.h"
#include "web_page.h"
#include "history.h"
#include "panel_config.h"
#include <WiFi.h>
#include <DNSServer.h>
#include <lwip/sockets.h>
#include <ArduinoJson.h>
#include <esp_random.h>
#include <esp_heap_caps.h>
#include <esp_http_server.h>
#include <freertos/semphr.h>

static volatile bool active = false;   // read by the server's task too
static uint32_t lastUse = 0;
static bool awaiting = false;   // no phone has the page yet, or it has just been sent again
static bool loaded = false;
static const uint32_t IDLE_MS = 15UL * 60 * 1000;

static char ssid[33];
static char password[12];
// The page is at an address only the screen shows: http://<screen>/<8 random letters>. That keeps
// out others on the same Wi-Fi, and websites open on the phone, without a login. The letters
// never change, so the page can be bookmarked. On the setup network every address leads to it:
// its password already keeps others out.
static char path[10];
static char apUrl[40], homeUrl[40];
static bool onHome = false;   // serving on your own Wi-Fi rather than the setup network

const char *web_ssid() { return ssid; }
const char *web_password() { return password; }
const char *web_url() { return onHome ? homeUrl : apUrl; }
bool web_on_home() { return active && onHome; }

static void touch() { lastUse = millis(); }

// ---------- Requests ----------
// The server has its own task, so a slow phone or a poor signal never holds up the switches.
// It receives a whole request, hands it to the main loop through this one slot, and sends the
// reply once the loop has filled it in. So everything the page does happens in the main loop,
// and nothing else needs a lock.
struct Request {
    bool post;
    String uri;            // after the private address: "" is the page itself
    uint32_t rev;          // ?rev=, the layout this one was made from
    bool hasRev;
    String body;
    int code;              // the reply
    const char *type;
    const char *fixed;     // text in flash, instead of out
    String out;
};
static Request req;
enum { SLOT_FREE, SLOT_WAITING, SLOT_TAKEN };
static volatile int slot = SLOT_FREE;
static portMUX_TYPE slotLock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t replied;
static const size_t MAX_BODY = 24 * 1024;
static const uint32_t BODY_MS = 10000, WAIT_MS = 5000;

static bool move_slot(int from, int to) {
    portENTER_CRITICAL(&slotLock);
    bool ok = slot == from;
    if (ok) slot = to;
    portEXIT_CRITICAL(&slotLock);
    return ok;
}

static void reply_ok() { req.out = "{\"ok\":true}"; }

static void reply_error(int code, const char *err) {
    JsonDocument d;
    d["error"] = err;
    req.code = code;
    req.out = "";
    serializeJson(d, req.out);
}

static void reply(bool ok, const char *err) {
    if (ok) reply_ok();
    else reply_error(400, err);
}

// Main loop: do what the page asked, and fill in the reply
static void handle() {
    req.code = 200;
    req.type = "application/json";
    req.fixed = nullptr;
    req.out = "";
    if (!active) { reply_error(503, "Setup is closed on the screen"); return; }
    const String &u = req.uri;
    char err[128] = "";

    if (!req.post) {
        if (u == "" || u == "/") {
            touch();
            req.type = "text/html; charset=utf-8";
            req.fixed = WEB_PAGE;
            awaiting = true;
        } else if (u == "/api/state") {
            // Not counted as use: an open page polls this, and would keep Wi-Fi on for ever
            if (awaiting) { awaiting = false; loaded = true; }   // the page arrived and is running
            panel_state_json(req.out);
        } else if (u == "/api/scan") {   // how looking for networks is going
            net_scan_json(req.out);
        } else reply_error(404, "Not found");
        return;
    }

    JsonDocument d;
    if (u == "/api/config") {   // read by panel_apply_config
        touch();
        bool old = !req.hasRev;
        if (old) strlcpy(err, "This page is out of date: reload it", sizeof(err));
        else if (panel_apply_config(req.body, req.rev, old, err, sizeof(err))) {
            d["ok"] = true;
            d["rev"] = config_rev();
            serializeJson(d, req.out);
            return;
        }
        reply_error(old ? 409 : 400, err);
        return;
    }
    if (req.body.length() && deserializeJson(d, req.body)) { reply_error(400, "Bad request"); return; }
    if (u == "/api/time") {   // sent by the page itself, so not counted as use
        if (d["t"].is<uint32_t>()) hist_set_time(d["t"].as<uint32_t>(), "the setup page");
        reply_ok();
        return;
    }
    touch();
    if (u == "/api/sense") {
        bool ok = panel_set_sensing(d["unit"] | -1, d["mask"] | -1, err, sizeof(err));
        reply(ok, err);
    } else if (u == "/api/alarm") {
        bool ok = panel_set_alarm(d["unit"] | -1, d["ch"] | -1, err, sizeof(err));
        reply(ok, err);
    } else if (u == "/api/test") {
        bool ok = panel_test_channel(d["unit"] | -1, d["ch"] | -1, err, sizeof(err));
        reply(ok, err);
    } else if (u == "/api/alive") {   // someone is typing or tapping on the page: don't close setup on them
        reply_ok();
    } else if (u == "/api/scan") {
        net_scan_start();
        reply_ok();
    } else if (u == "/api/bmv") {
        bool ok = true;
        if (d["key"].is<const char *>()) ok = panel_set_bmv_key(d["key"] | "", err, sizeof(err));
        if (ok && d["show"].is<int>()) ok = panel_set_bmv_show(d["show"] | -1, err, sizeof(err));
        if (ok && d["test"].is<bool>()) panel_set_test(d["test"] | false);
        reply(ok, err);
    } else if (u == "/api/night") {
        panel_set_auto_night(d["on"] | true);
        reply_ok();
    } else if (u == "/api/wifi") {
        bool ok = net_set(d["ssid"] | "", d["pass"] | "", err, sizeof(err));
        reply(ok, err);
    } else reply_error(404, "Not found");
}

// ---------- The server's task ----------
static esp_err_t send(httpd_req_t *r, int code, const char *type, const char *text) {
    char status[8];
    snprintf(status, sizeof(status), "%d", code);
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, type);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
    return httpd_resp_send(r, text, HTTPD_RESP_USE_STRLEN);
}

// ---------- "Sign in to Wi-Fi" ----------
// A phone that joins a Wi-Fi looks for the internet. On the setup network every name leads to
// this screen, and every address to the setup page, so the phone offers "Sign in to Wi-Fi".
// That opens the page over the Wi-Fi even if mobile data is on.
static const IPAddress AP_IP(192, 168, 4, 1);
static DNSServer names;

// Not for your own Wi-Fi, which the screen can join while the setup network is on
static bool on_setup_network(httpd_req_t *r) {
    sockaddr_storage a = {};
    socklen_t len = sizeof(a);
    if (getsockname(httpd_req_to_sockfd(r), (sockaddr *)&a, &len) != 0) return false;
    uint32_t ip = a.ss_family == AF_INET6 ? ((sockaddr_in6 *)&a)->sin6_addr.un.u32_addr[3] : ((sockaddr_in *)&a)->sin_addr.s_addr;
    return ip == (uint32_t)AP_IP;
}

// Returning ESP_FAIL closes the connection
static esp_err_t on_request(httpd_req_t *r) {
    if (!active) return ESP_FAIL;
    // Anything not under the private address: say where the page is, but not its address
    size_t n = strlen(path);
    char after = strncmp(r->uri, path, n) ? 'x' : r->uri[n];
    if (after && after != '/' && after != '?') {
        if (r->method == HTTP_GET && on_setup_network(r)) {
            httpd_resp_set_hdr(r, "Location", apUrl);
            send(r, 302, "text/plain", "");
            return ESP_FAIL;   // phones ask often: keep the connections for the page
        }
        send(r, 404, "text/html; charset=utf-8", "<!doctype html><meta name=viewport content='width=device-width'>"
            "<title>Switch panel</title><p style='font:18px sans-serif;margin:2em'>To open the setup page, scan the QR code on the screen, "
            "or type the full address shown under it.");
        return r->content_len ? ESP_FAIL : ESP_OK;   // a body was never read: don't take it for a request
    }
    if (r->content_len > MAX_BODY) {
        send(r, 413, "application/json", "{\"error\":\"Too big\"}");
        return ESP_FAIL;
    }

    static char buf[1024];   // this task only
    req.post = r->method == HTTP_POST;
    req.body = "";
    if (!req.body.reserve(r->content_len)) return ESP_FAIL;
    uint32_t from = millis();
    for (size_t left = r->content_len; left;) {
        int got = httpd_req_recv(r, buf, min(left, sizeof(buf)));
        if (got <= 0 || millis() - from > BODY_MS) return ESP_FAIL;
        req.body.concat(buf, got);
        left -= got;
    }
    const char *q = strchr(r->uri, '?');
    req.uri = r->uri + n;
    if (q) req.uri.remove(q - r->uri - n);
    char rev[12] = "";
    req.hasRev = httpd_req_get_url_query_str(r, buf, sizeof(buf)) == ESP_OK && httpd_query_key_value(buf, "rev", rev, sizeof(rev)) == ESP_OK;
    req.rev = strtoul(rev, nullptr, 10);

    move_slot(SLOT_FREE, SLOT_WAITING);
    if (xSemaphoreTake(replied, pdMS_TO_TICKS(WAIT_MS)) != pdTRUE) {
        if (move_slot(SLOT_WAITING, SLOT_FREE)) return send(r, 503, "application/json", "{\"error\":\"The screen is busy. Try again.\"}");
        xSemaphoreTake(replied, portMAX_DELAY);   // the loop has just started on it
    }
    esp_err_t e = send(r, req.code, req.type, req.fixed ? req.fixed : req.out.c_str());
    move_slot(SLOT_TAKEN, SLOT_FREE);
    return e;
}

// Setup closed: nobody gets a connection
static esp_err_t on_open(httpd_handle_t, int) { return active ? ESP_OK : ESP_FAIL; }

// Started the first time setup is opened, then left running: stopping it would mean waiting
// for whatever it's sending.
static bool start_server() {
    static httpd_handle_t server = nullptr;
    if (server) return true;
    if (!replied) replied = xSemaphoreCreateBinary();
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 6144;
    c.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;   // internal memory is short
    c.core_id = 0;               // the main loop has core 1
    c.max_req_hdr_len = 4096;    // some browsers send a lot
    c.max_open_sockets = 7;    // a phone opens two or three
    c.lru_purge_enable = true;   // a new connection replaces the oldest
    c.recv_wait_timeout = 3;
    c.send_wait_timeout = 3;
    c.open_fn = on_open;
    c.uri_match_fn = httpd_uri_match_wildcard;
    if (!replied || httpd_start(&server, &c) != ESP_OK) {
        server = nullptr;
        Log.println("Setup page's server failed to start");
        return false;
    }
    httpd_uri_t all = {};
    all.uri = "/*";
    all.handler = on_request;
    all.method = HTTP_GET;
    httpd_register_uri_handler(server, &all);
    all.method = HTTP_POST;
    httpd_register_uri_handler(server, &all);
    return true;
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
}

bool web_start() {
    if (active) { touch(); return true; }
    awaiting = true;   // also counts a page left open from last time
    loaded = false;
    // On your own Wi-Fi: serve the page there, no setup network needed
    if (net_connected()) {
        snprintf(homeUrl, sizeof(homeUrl), "http://%s%s", net_ip().c_str(), path);
        if (!start_server()) return false;
        onHome = true;
        active = true;
        touch();
        Log.printf("Setup page on %s, %s\n", net_ssid(), net_ip().c_str());
        return true;
    }
    onHome = false;
    // Your Wi-Fi is saved but not in range: stop looking while the setup network is on
    net_pause();
    WiFi.mode(net_configured() ? WIFI_AP_STA : WIFI_AP);
    bool ap = WiFi.softAP(ssid, password);
    if (!ap) Log.println("Wi-Fi access point failed to start");
    if (!ap || !start_server()) {
        WiFi.softAPdisconnect(true);
        WiFi.mode(net_configured() ? WIFI_STA : WIFI_OFF);
        net_resume();
        return false;
    }
    names.setTTL(0);   // the phone mustn't remember these once it's back on the internet
    if (!names.start(53, "*", AP_IP)) Log.println("Phones won't be asked to sign in to the setup Wi-Fi");
    active = true;
    touch();
    Log.printf("Wi-Fi on: %s\n", ssid);   // not the password or the page's address
    return true;
}

void web_stop() {
    if (!active) return;
    if (onHome) {
        onHome = false;
        active = false;
        Log.println("Setup page off");
        return;
    }
    names.stop();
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
    if (move_slot(SLOT_WAITING, SLOT_TAKEN)) {
        handle();
        xSemaphoreGive(replied);
    }
    return active && millis() - lastUse > IDLE_MS;
}
