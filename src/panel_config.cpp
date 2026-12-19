#include "panel_config.h"
#include "net.h"
#include "circuits.h"
#include <LittleFS.h>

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
    c.n_groups = sizeof(DEFAULT_GROUPS) / sizeof(DEFAULT_GROUPS[0]);
    for (int g = 0; g < c.n_groups; g++) copy_name(c.groups[g], DEFAULT_GROUPS[g]);
    c.n = sizeof(DEFAULT_CIRCUITS) / sizeof(DEFAULT_CIRCUITS[0]);
    for (int i = 0; i < c.n; i++) {
        const DefaultCircuit &d = DEFAULT_CIRCUITS[i];
        copy_name(c.c[i].name, d.name);
        c.c[i].bulb = d.bulb;
        c.c[i].unit = d.unit;
        c.c[i].ch = d.channel;
        c.c[i].group = d.group;
    }
}

int config_find(uint8_t unit, uint8_t ch) {
    for (int i = 0; i < cfg.n; i++)
        if (cfg.c[i].unit == unit && cfg.c[i].ch == ch) return i;
    return -1;
}

static bool parse_ref(const char *s, CircuitRef &r) {
    unsigned u, c;
    if (!s || sscanf(s, "%u.%u", &u, &c) != 2 || u > 252 || c < 1 || c > 28) return false;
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

    static PanelCfg c;   // static: too big for the stack
    memset(&c, 0, sizeof(c));
    copy_name(c.title, doc["title"] | "");

    JsonArrayConst groups = doc["groups"];
    if (groups.size() > MAX_GROUPS) { snprintf(err, errlen, "At most %d groups", MAX_GROUPS); return false; }
    for (JsonVariantConst g : groups) {
        copy_name(c.groups[c.n_groups], g | "");
        if (!c.groups[c.n_groups][0]) { snprintf(err, errlen, "Group %d has no name", c.n_groups + 1); return false; }
        c.n_groups++;
    }

    JsonArrayConst circuits = doc["circuits"];
    if (circuits.size() > MAX_CIRCUITS) { snprintf(err, errlen, "At most %d circuits", MAX_CIRCUITS); return false; }
    if (circuits.size() && !c.n_groups) { snprintf(err, errlen, "Add a group first"); return false; }
    for (JsonVariantConst v : circuits) {
        CircuitCfg &k = c.c[c.n];
        copy_name(k.name, v["name"] | "");
        int unit = v["unit"] | -1, ch = v["ch"] | -1, group = v["group"] | -1;
        char who[NAME_LEN + 16];
        snprintf(who, sizeof(who), "%s", k.name[0] ? k.name : "A circuit");
        if (!k.name[0]) { snprintf(err, errlen, "Circuit %d has no name", c.n + 1); return false; }
        if (unit < 0 || unit > 252) { snprintf(err, errlen, "%s: unit must be 0-252", who); return false; }
        if (ch < 1 || ch > 28) { snprintf(err, errlen, "%s: channel must be 1-28", who); return false; }
        if (group < 0 || group >= c.n_groups) { snprintf(err, errlen, "%s: no such group", who); return false; }
        for (int j = 0; j < c.n; j++) {
            if (c.c[j].unit == unit && c.c[j].ch == ch) {
                snprintf(err, errlen, "%s and %s are both unit %d channel %d", c.c[j].name, k.name, unit, ch);
                return false;
            }
        }
        k.unit = unit;
        k.ch = ch;
        k.group = group;
        k.bulb = v["bulb"] | false;
        k.confirm = v["confirm"] | false;
        k.sun_timer = v["suntimer"] | false;
        int timer = v["timer"] | 0;
        if (timer < 0 || timer > 1440) { snprintf(err, errlen, "%s: timer must be 0-1440 minutes", who); return false; }
        k.timer_min = timer;
        if (!parse_refs(v["off"], k.off, k.n_off, who, err, errlen)) return false;
        if (!parse_refs(v["with"], k.with, k.n_with, who, err, errlen)) return false;
        c.n++;
    }
    out = c;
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
    JsonArray groups = obj["groups"].to<JsonArray>();
    for (int g = 0; g < c.n_groups; g++) groups.add(c.groups[g]);
    JsonArray circuits = obj["circuits"].to<JsonArray>();
    for (int i = 0; i < c.n; i++) {
        const CircuitCfg &k = c.c[i];
        JsonObject o = circuits.add<JsonObject>();
        o["name"] = k.name;
        o["bulb"] = k.bulb;
        o["unit"] = k.unit;
        o["ch"] = k.ch;
        o["group"] = k.group;
        o["timer"] = k.timer_min;
        o["confirm"] = k.confirm;
        o["suntimer"] = k.sun_timer;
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

void config_load() {
    set_defaults(cfg);
    // Don't format at the first sign of trouble: that would wipe a layout that might
    // still be read. Format only if it can't be mounted at all, so saving works again.
    if (!LittleFS.begin(false)) {
        Log.println("Flash file system damaged: formatting, using the default layout");
        cfg_lost = true;
        LittleFS.begin(true);
        return;
    }
    bool any = LittleFS.exists(CONFIG_FILE) || LittleFS.exists(CONFIG_BAK);
    if (!any) { Log.println("No saved layout: using the default"); return; }
    if (load_file(CONFIG_FILE)) {
        Log.printf("Layout loaded: %u circuits in %u groups\n", cfg.n, cfg.n_groups);
        return;
    }
    if (load_file(CONFIG_BAK)) {
        Log.printf("Layout loaded from the backup: %u circuits in %u groups\n", cfg.n, cfg.n_groups);
        return;
    }
    Log.println("Saved layout lost: using the default");
    set_defaults(cfg);
    cfg_lost = true;
}

// Write to a temporary file, then swap it in, keeping the previous layout as a backup,
// so a power cut while saving can't leave no usable layout.
bool config_save() {
    JsonDocument doc;
    config_to_json(cfg, doc.to<JsonObject>());
    File f = LittleFS.open(CONFIG_TMP, "w");
    if (!f) return false;
    bool ok = serializeJson(doc, f) > 0;
    f.close();
    if (!ok) return false;
    if (LittleFS.exists(CONFIG_FILE)) {
        LittleFS.remove(CONFIG_BAK);
        LittleFS.rename(CONFIG_FILE, CONFIG_BAK);
    }
    if (!LittleFS.rename(CONFIG_TMP, CONFIG_FILE)) return false;
    cfg_lost = false;
    return true;
}
