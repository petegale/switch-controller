#include "panel_config.h"
#include "net.h"
#include "circuits.h"
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <Preferences.h>

PanelCfg cfg;

static const char *CONFIG_FILE = "/panel.json";

// Names are drawn with fonts that only have plain ASCII: anything else becomes '?'.
static void copy_name(char *dst, const char *src) {
    int n = 0;
    for (; src && *src && n < NAME_LEN - 1; src++) {
        unsigned char ch = *src;
        if ((ch & 0xC0) == 0x80) continue;   // UTF-8 continuation byte: skip
        dst[n++] = (ch >= 0x20 && ch < 0x7F) ? ch : '?';
    }
    while (n > 0 && dst[n - 1] == ' ') n--;
    dst[n] = 0;
}

static void set_defaults(PanelCfg &c) {
    memset(&c, 0, sizeof(c));
    copy_name(c.title, DEFAULT_TITLE);
    c.n = sizeof(DEFAULT_CIRCUITS) / sizeof(DEFAULT_CIRCUITS[0]);
    for (int i = 0; i < c.n; i++) {
        const DefaultCircuit &d = DEFAULT_CIRCUITS[i];
        copy_name(c.c[i].name, d.name);
        c.c[i].bulb = d.bulb;
        c.c[i].unit = d.unit;
        c.c[i].ch = d.channel;
    }
}

int config_find(uint8_t unit, uint8_t ch) {
    for (int i = 0; i < cfg.n; i++)
        if (cfg.c[i].unit == unit && cfg.c[i].ch == ch) return i;
    return -1;
}

static bool parse_ref(const char *s, CircuitRef &r) {
    unsigned u, c;
    int used = 0;
    // Digits only, and nothing after them: the setup page puts these in its HTML
    if (!s || !isdigit((unsigned char)s[0]) || strspn(s, "0123456789.") != strlen(s) || strlen(s) > 6) return false;
    if (sscanf(s, "%u.%u%n", &u, &c, &used) != 2 || s[used] || u > 252 || c < 1 || c > 28) return false;
    r = make_ref(u, c);
    return true;
}

static bool parse_refs(JsonVariantConst arr, CircuitRef *out, uint8_t &n, const char *who,
                       char *err, size_t errlen) {
    n = 0;
    if (arr.isNull()) return true;
    if (!arr.is<JsonArrayConst>()) { snprintf(err, errlen, "%s: rule list must be a list", who); return false; }
    for (JsonVariantConst v : arr.as<JsonArrayConst>()) {
        if (n >= MAX_LINKS) { snprintf(err, errlen, "%s: at most %d circuits per rule", who, MAX_LINKS); return false; }
        if (!parse_ref(v.as<const char *>(), out[n])) {
            snprintf(err, errlen, "%s: rule target must be \"unit.channel\", like \"1.4\"", who);
            return false;
        }
        n++;
    }
    return true;
}

bool config_from_json(const char *json, size_t len, PanelCfg &out, char *err, size_t errlen) {
    JsonDocument doc;
    DeserializationError e = deserializeJson(doc, json, len);
    if (e) { snprintf(err, errlen, "Not a valid layout file (%s)", e.c_str()); return false; }

    static PanelCfg *room = (PanelCfg *)heap_caps_malloc(sizeof(PanelCfg), MALLOC_CAP_SPIRAM);   // too big for the stack
    if (!room) { snprintf(err, errlen, "Out of memory"); return false; }
    PanelCfg &c = *room;
    memset(&c, 0, sizeof(c));
    copy_name(c.title, doc["title"] | "");

    JsonArrayConst circuits = doc["circuits"];
    if (circuits.size() > MAX_CIRCUITS) { snprintf(err, errlen, "At most %d circuits", MAX_CIRCUITS); return false; }
    // Layouts saved before groups were dropped: keep the order the screen showed them in
    static uint8_t old_group[MAX_CIRCUITS];
    for (JsonVariantConst v : circuits) {
        CircuitCfg &k = c.c[c.n];
        copy_name(k.name, v["name"] | "");
        int unit = v["unit"] | -1, ch = v["ch"] | -1;
        char who[NAME_LEN + 16];
        snprintf(who, sizeof(who), "%s", k.name[0] ? k.name : "A circuit");
        if (!k.name[0]) { snprintf(err, errlen, "Circuit %d has no name", c.n + 1); return false; }
        if (unit < 0 || unit > 252) { snprintf(err, errlen, "%s: unit must be 0-252", who); return false; }
        if (ch < 1 || ch > 28) { snprintf(err, errlen, "%s: channel must be 1-28", who); return false; }
        for (int j = 0; j < c.n; j++) {
            if (c.c[j].unit == unit && c.c[j].ch == ch) {
                snprintf(err, errlen, "%s and %s are both unit %d channel %d", c.c[j].name, k.name, unit, ch);
                return false;
            }
        }
        k.unit = unit;
        k.ch = ch;
        old_group[c.n] = v["group"] | 0;
        k.bulb = v["bulb"] | false;
        k.confirm = v["confirm"] | false;
        k.sun_off = v["suntimer"] | false;
        int timer = v["timer"] | 0;
        if (timer < 0 || timer > 1440) { snprintf(err, errlen, "%s: timer must be 0-1440 minutes", who); return false; }
        k.timer_min = timer;
        if (!parse_refs(v["off"], k.off, k.n_off, who, err, errlen)) return false;
        if (!parse_refs(v["with"], k.with, k.n_with, who, err, errlen)) return false;
        c.n++;
    }
    for (int i = 1; i < c.n; i++) {   // stable sort by the old group
        for (int j = i; j > 0 && old_group[j - 1] > old_group[j]; j--) {
            CircuitCfg t = c.c[j]; c.c[j] = c.c[j - 1]; c.c[j - 1] = t;
            uint8_t g = old_group[j]; old_group[j] = old_group[j - 1]; old_group[j - 1] = g;
        }
    }
    out = c;
    return true;
}

// Follows each circuit coming on through everything the rules would then switch.
// The setup page does the same check (conflict() in web_page.h).
bool config_rules_ok(const PanelCfg &c, char *err, size_t errlen) {
    auto find = [&](CircuitRef r) {
        for (int i = 0; i < c.n; i++) if (make_ref(c.c[i].unit, c.c[i].ch) == r) return i;
        return -1;
    };
    for (int start = 0; start < c.n; start++) {
        int8_t want[MAX_CIRCUITS] = {};   // 1 = turned on, -1 = turned off
        uint8_t queue[MAX_CIRCUITS];
        int head = 0, tail = 0, clash = -1;
        auto set = [&](int i, int8_t v) {
            if (i < 0 || want[i] == v) return;
            if (want[i]) { clash = i; return; }
            want[i] = v;
            queue[tail++] = i;
        };
        set(start, 1);
        while (head < tail && clash < 0) {
            int i = queue[head++];
            const CircuitCfg &k = c.c[i];
            if (want[i] > 0) for (int j = 0; j < k.n_off && clash < 0; j++) set(find(k.off[j]), -1);
            for (int j = 0; j < k.n_with && clash < 0; j++) set(find(k.with[j]), want[i]);
        }
        if (clash < 0) continue;
        if (clash == start) snprintf(err, errlen, "When %s comes on, the rules would turn it straight off again", c.c[start].name);
        else snprintf(err, errlen, "When %s comes on, the rules would turn %s both on and off", c.c[start].name, c.c[clash].name);
        return false;
    }
    return true;
}

static void add_refs(JsonArray arr, const CircuitRef *r, int n) {
    char buf[12];
    for (int i = 0; i < n; i++) {
        snprintf(buf, sizeof(buf), "%u.%u", ref_unit(r[i]), ref_ch(r[i]));
        arr.add(buf);
    }
}

void config_to_json(const PanelCfg &c, JsonObject obj) {
    obj["title"] = c.title;
    JsonArray circuits = obj["circuits"].to<JsonArray>();
    for (int i = 0; i < c.n; i++) {
        const CircuitCfg &k = c.c[i];
        JsonObject o = circuits.add<JsonObject>();
        o["name"] = k.name;
        o["bulb"] = k.bulb;
        o["unit"] = k.unit;
        o["ch"] = k.ch;
        o["timer"] = k.timer_min;
        o["confirm"] = k.confirm;
        o["suntimer"] = k.sun_off;
        add_refs(o["off"].to<JsonArray>(), k.off, k.n_off);
        add_refs(o["with"].to<JsonArray>(), k.with, k.n_with);
    }
}

bool cfg_lost = false;

static const char *CONFIG_BAK = "/panel.bak";
static const char *CONFIG_TMP = "/panel.tmp";

static bool load_file(const char *path) {
    File f = LittleFS.open(path, "r");
    if (!f) return false;
    String json = f.readString();
    f.close();
    char err[96];
    if (!config_from_json(json.c_str(), json.length(), cfg, err, sizeof(err))) {
        Log.printf("%s not usable (%s)\n", path, err);
        return false;
    }
    return true;
}

// Kept apart from the layout file, to tell a lost layout from a new screen
static bool was_saved() {
    Preferences p;
    p.begin("layout", false);
    bool b = p.getBool("saved", false);
    p.end();
    return b;
}
static void remember_saved() {
    if (was_saved()) return;
    Preferences p;
    p.begin("layout", false);
    p.putBool("saved", true);
    p.end();
}

// The default names may not match this boat's wiring, so a lost layout shows plain
// channel numbers instead
static void set_lost() {
    set_defaults(cfg);
    for (int i = 0; i < cfg.n; i++) {
        snprintf(cfg.c[i].name, NAME_LEN, "Unit %u.%u", cfg.c[i].unit, cfg.c[i].ch);
        cfg.c[i].bulb = false;
    }
    cfg_lost = true;
}

void config_load() {
    set_defaults(cfg);
    // Don't format at the first sign of trouble: that would wipe a layout that might
    // still be read. Format only if it can't be mounted at all, so saving works again.
    if (!LittleFS.begin(false) && !LittleFS.begin(false)) {
        Log.println("Flash file system damaged: formatting");
        LittleFS.begin(true);
        if (was_saved()) set_lost();
        return;
    }
    bool any = LittleFS.exists(CONFIG_FILE) || LittleFS.exists(CONFIG_BAK);
    if (!any && was_saved()) { Log.println("Saved layout missing"); set_lost(); return; }
    if (!any) { Log.println("No saved layout: using the default"); return; }
    if (load_file(CONFIG_FILE)) {
        Log.printf("Layout loaded: %u circuits\n", cfg.n);
        remember_saved();
        return;
    }
    if (load_file(CONFIG_BAK)) {
        Log.printf("Layout loaded from the backup: %u circuits\n", cfg.n);
        return;
    }
    Log.println("Saved layout lost: showing channel numbers");
    set_lost();
}

// Write to a temporary file, then swap it in, keeping the previous layout as a backup,
// so a power cut while saving can't leave no usable layout.
bool config_save(const PanelCfg &c) {
    JsonDocument doc;
    config_to_json(c, doc.to<JsonObject>());
    if (doc.overflowed()) return false;   // out of memory: part of the layout is missing
    const size_t want = measureJson(doc);
    File f = LittleFS.open(CONFIG_TMP, "w");
    if (!f) return false;
    bool ok = serializeJson(doc, f) == want;
    f.close();
    // Read back what reached the flash: a cut-off file mustn't replace the good one
    if (ok) {
        f = LittleFS.open(CONFIG_TMP, "r");
        ok = f && f.size() == want;
        if (f) f.close();
    }
    if (!ok) { LittleFS.remove(CONFIG_TMP); return false; }
    if (LittleFS.exists(CONFIG_FILE)) {
        LittleFS.remove(CONFIG_BAK);
        LittleFS.rename(CONFIG_FILE, CONFIG_BAK);
    }
    if (!LittleFS.rename(CONFIG_TMP, CONFIG_FILE)) return false;
    cfg_lost = false;
    remember_saved();
    return true;
}

uint32_t config_rev() {
    JsonDocument doc;
    config_to_json(cfg, doc.to<JsonObject>());
    String json;
    serializeJson(doc, json);
    uint32_t h = 2166136261u;   // FNV-1a
    for (size_t i = 0; i < json.length(); i++) h = (h ^ (uint8_t)json[i]) * 16777619u;
    return h;
}
