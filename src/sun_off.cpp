#include "sun_off.h"
#include "rules.h"
#include "sun.h"
#include "history.h"
#include "net.h"

// ---------- off after sunrise ----------
//
// A circuit set up for it (the anchor light) switches off 30 minutes after sunrise,
// unless "Leave it on" is tapped on its card: that lasts until it's next switched off, so it
// can't be left that way by mistake. It's switched on by hand. Sunrise comes from the
// clock and the boat's last position, both kept through a power cut, so it works with the
// instruments off. It switches off once a morning: turned back on after that, it stays on
// until the next. If it doesn't go off, there's an alert and it's tried again every minute
// until sunset. If the screen or the switch unit had no power at the time, it catches up
// when they're back, as long as it's before sunset.

static float boatLat = NAN, boatLon = NAN;

// Some GPS units send 0, 0 until they have a fix. Sunrise there could be hours out.
static bool no_fix(double lat, double lon) { return fabs(lat) < 0.01 && fabs(lon) < 0.01; }

void save_position(double lat, double lon, const char *from) {
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180 || no_fix(lat, lon)) return;
    bool first = isnan(boatLat);
    // Kept in flash when it moves about 3 miles, so a passage doesn't wear the flash out
    if (first || fabsf(boatLat - lat) > 0.05f || fabsf(boatLon - lon) > 0.05f / cosf(lat * M_PI / 180)) {
        prefs.putFloat("lat", lat);
        prefs.putFloat("lon", lon);
        if (first) Log.printf("Position from %s: %.3f, %.3f\n", from, lat, lon);
    }
    boatLat = lat; boatLon = lon;
}

void on_position(const tN2kMsg &msg) {
    double lat, lon;
    if (msg.PGN == 129025L) {
        if (!ParseN2kPGN129025(msg, lat, lon)) return;
    } else {
        unsigned char sid; uint16_t days; double secs, alt; tN2kGNSStype gt; tN2kGNSSmethod gm;
        unsigned char nsat; double hdop, pdop, geo; unsigned char nref; tN2kGNSStype rt; uint16_t rid; double age;
        if (!ParseN2kPGN129029(msg, sid, days, secs, lat, lon, alt, gt, gm, nsat, hdop, pdop, geo, nref, rt, rid, age)) return;
        if (gm == N2kGNSSm_noGNSS) return;
    }
    if (N2kIsNA(lat) || N2kIsNA(lon)) return;
    save_position(lat, lon, "NMEA 2000");
}

static const uint32_t AFTER_SUNRISE = 30 * 60, AFTER_SUNSET = 30 * 60;
static const uint32_t SUN_WARN_MS = 15000;   // after start-up, time for the instruments to send the time and position
// keep: "Leave it on" was tapped, this time on. Kept through a restart. done: the last switch-off time dealt with (UTC seconds)
struct SunSaved { uint16_t ref; uint8_t keep, spare; uint32_t done; };
static SunSaved sun[MAX_CIRCUITS];
static uint32_t sunTried[MAX_CIRCUITS];      // when each was last told to go off (0 = not yet)
static const uint32_t SUN_RETRY_MS = 60000;

static void sun_save() { prefs.putBytes("sunoff", sun, sizeof(sun)); }

static SunSaved *sun_find(int circuit) {
    uint16_t ref = make_ref(cfg.c[circuit].unit, cfg.c[circuit].ch);
    for (SunSaved &t : sun) if (t.ref == ref) return &t;
    for (SunSaved &t : sun) {
        if (t.ref) continue;
        t = { ref, 0, 0, hist_now() };   // a sunrise already past doesn't count
        sun_save();
        return &t;
    }
    return nullptr;
}

// Dark from half an hour after sunset until sunrise. Where the sun is back sooner than that, it
// doesn't get dark.
bool sun_last_turn(uint32_t &at, bool &dark) {
    uint32_t now = hist_now(), rise = 0, dusk = 0, r, s;
    if (!now || isnan(boatLat)) return false;
    for (uint32_t d = now / 86400 - 2; d <= now / 86400 + 1; d++) {
        if (!sun_rise_set(d, boatLat, boatLon, r, s)) continue;
        if (r <= now && r > rise) rise = r;
        if (s + AFTER_SUNSET <= now && s + AFTER_SUNSET > dusk) dusk = s + AFTER_SUNSET;
    }
    if (!rise || !dusk) return false;
    dark = dusk - AFTER_SUNSET > rise;
    at = dark ? dusk : rise;
    return true;
}

// The switch-off time in the morning of UTC day d, and the sunset that follows it
static bool sun_off_at(uint32_t d, uint32_t &off, uint32_t &sunset) {
    uint32_t r, s, r2;
    if (!sun_rise_set(d, boatLat, boatLon, r, s)) return false;
    off = r + AFTER_SUNRISE;
    if (s < r && !sun_rise_set(d + 1, boatLat, boatLon, r2, s)) return false;
    sunset = s;
    return true;
}

// "Leave it on" was tapped, and it's still on
static bool sun_kept(int circuit) {
    if (!cfg.c[circuit].sun_off) return false;
    const SunSaved *t = sun_find(circuit);
    return t && t->keep;
}

// When a circuit's own setting next switches it off. 0 if it has none, it's being left on,
// or the time or position isn't known.
static uint32_t own_time(int circuit) {
    uint32_t now = hist_now(), off, sunset;
    if (!cfg.c[circuit].sun_off || sun_kept(circuit) || !now || isnan(boatLat)) return 0;
    for (uint32_t d = now / 86400 - 1; d <= now / 86400 + 2; d++)
        if (sun_off_at(d, off, sunset) && off > now) return off;
    return 0;
}

static bool reported_on(int circuit) {
    const CircuitCfg &c = cfg.c[circuit];
    const Unit *u = unit_get(c.unit, false);
    return unit_live(u) && u->known && !unit_dup(u) && ((u->on | u->fault) & (1u << (c.ch - 1)));
}

bool sun_can_keep(int circuit) {
    return circuit >= 0 && circuit < cfg.n && reported_on(circuit) && own_time(circuit);
}

void sun_keep(int circuit) {
    SunSaved *t = sun_can_keep(circuit) ? sun_find(circuit) : nullptr;
    if (!t) return;
    t->keep = 1;
    sun_save();
    Log.printf("%s: left on\n", cfg.c[circuit].name);
}

// Off, however it was switched: back to normal for the next time it's on
void sun_heard(const Unit *u) {
    for (SunSaved &t : sun) {
        if (!t.ref || !t.keep || ref_unit(t.ref) != u->id) continue;
        uint32_t bit = 1u << (ref_ch(t.ref) - 1);
        if (!(u->avail & bit) || ((u->on | u->fault) & bit)) continue;
        t.keep = 0;
        sun_save();
    }
}

// When a circuit that's on will go off after sunrise: by its own setting, or because it
// follows one that will. 0 if it won't.
uint32_t sun_goes_off(int circuit) {
    if (circuit < 0 || circuit >= cfg.n) return 0;
    uint32_t seen = 1u << circuit, best = 0;   // the circuit, then those it follows, and so on
    uint8_t queue[MAX_CIRCUITS] = { (uint8_t)circuit };
    for (int head = 0, tail = 1; head < tail; head++) {
        int i = queue[head];
        uint32_t at = own_time(i);
        if (at && (!best || at < best)) best = at;
        CircuitRef ref = make_ref(cfg.c[i].unit, cfg.c[i].ch);
        for (int l = 0; l < cfg.n; l++) {
            const CircuitCfg &c = cfg.c[l];
            if (seen & (1u << l)) continue;
            bool leads = false;
            for (int j = 0; j < c.n_with; j++) leads |= c.with[j] == ref;
            const Unit *u = leads ? unit_get(c.unit, false) : nullptr;
            if (!u || !((u->on | u->fault) & (1u << (c.ch - 1)))) continue;   // only one that's on can go off
            seen |= 1u << l;
            queue[tail++] = l;
        }
    }
    return best;
}

// What's stopping the sunrise switch-off from working, if any circuit is set up for it
const char *sun_blocked() {
    bool noTime = !hist_now();
    if ((!noTime && !isnan(boatLat)) || millis() < SUN_WARN_MS) return nullptr;
    for (int i = 0; i < cfg.n; i++) if (cfg.c[i].sun_off) return noTime ? "Time not set" : "No position";
    return nullptr;
}

void check_sun_off() {
    uint32_t now = hist_now();
    for (SunSaved &t : sun) {   // forget circuits no longer set up for this
        int i = t.ref ? config_find(ref_unit(t.ref), ref_ch(t.ref)) : -1;
        if (t.ref && (i < 0 || !cfg.c[i].sun_off)) { t = {}; sun_save(); }
    }
    if (!now || isnan(boatLat)) return;
    for (int i = 0; i < cfg.n; i++) {
        const CircuitCfg &c = cfg.c[i];
        if (!c.sun_off) continue;
        SunSaved *t = sun_find(i);
        if (!t || t->keep) continue;
        const Unit *u = unit_get(c.unit, false);
        if (!unit_live(u) || !u->known || unit_dup(u) || !(u->avail & (1u << (c.ch - 1)))) continue;   // wait till it can be switched
        for (uint32_t d = now / 86400 - 1; d <= now / 86400; d++) {
            uint32_t off, sunset;
            if (!sun_off_at(d, off, sunset) || now < off || now >= sunset || t->done >= off) continue;
            uint32_t bit = 1u << (c.ch - 1);
            // Done for today once it's off, or if it was turned on by hand since then
            bool isOff = !((u->on | u->fault) & bit);
            bool byHand = (u->sawOn & bit) && now - (millis() - u->onSince[c.ch - 1]) / 1000 >= off;
            if (isOff || byHand) {
                t->done = off;
                sun_save();
                continue;
            }
            uint32_t &tried = sunTried[t - sun];
            if (is_pending(c.unit, c.ch) || (tried && millis() - tried < SUN_RETRY_MS)) continue;
            tried = stamp(millis());
            Log.printf("30 minutes after sunrise: %s off\n", c.name);
            want_switch(c.unit, c.ch, false, BY_SUN);
        }
    }
}

void sun_begin() {
    if (prefs.isKey("lat")) { boatLat = prefs.getFloat("lat", NAN); boatLon = prefs.getFloat("lon", NAN); }
    if (no_fix(boatLat, boatLon)) boatLat = boatLon = NAN;   // saved by older firmware
    if (prefs.getBytesLength("sunoff") == sizeof(sun)) prefs.getBytes("sunoff", sun, sizeof(sun));
    if (prefs.isKey("suntimer")) prefs.remove("suntimer");   // from the older sunset timer
}

void sun_report() {
    if (isnan(boatLat)) { Log.println("No position yet"); return; }
    uint32_t now = hist_now();
    Log.printf("Position %.3f, %.3f\n", boatLat, boatLon);
    if (!now) { Log.println("Time not known yet"); return; }
    uint32_t r, s;
    char a[8], b[8];
    auto hm = [](uint32_t e, char *out) { time_t t = e; struct tm l; localtime_r(&t, &l); strftime(out, 8, "%H:%M", &l); };
    if (sun_rise_set(now / 86400, boatLat, boatLon, r, s)) { hm(r, a); hm(s, b); Log.printf("Today: sunrise %s, sunset %s\n", a, b); }
    for (int i = 0; i < cfg.n; i++) {
        if (!cfg.c[i].sun_off) continue;
        uint32_t at = own_time(i);
        if (at) hm(at, b);
        Log.printf("%s: %s%s\n", cfg.c[i].name, sun_kept(i) ? "left on" : "off after sunrise, next at ", sun_kept(i) ? "" : at ? b : "?");
    }
}
