#include "history.h"
#include "net.h"
#include "board.h"
#include <Arduino.h>
#include <LittleFS.h>
#include <math.h>

const float HIST_SCALE[HIST_METRICS] = { 10, 100, 10, 100, 10, 10, 10, 10, 10, 10 };

static const int NH = 31 * 24;   // hourly slots
static const int ND = 400;       // daily slots
static const uint16_t FREE_TANK = 0xFFFF;

struct Store {
    uint32_t magic;
    uint32_t hourStamp[NH];      // hour number + 1 (hour number = UTC seconds / 3600); 0 = empty
    uint32_t dayStamp[ND];       // day number + 1; 0 = empty
    uint16_t tankKey[HIST_TANKS];   // fluid type << 8 | instance, FREE_TANK = unused
    int16_t hourly[HIST_METRICS][NH];
    int16_t daily[HIST_METRICS][ND];
};
static const uint32_t MAGIC = 0x4B485332;   // "KHS2": with HM_AUX
static const char *FILE_NAME = "/hist.bin";
static const char *FILE_TMP = "/hist.tmp";

static Store *real = nullptr;
static Store *demo = nullptr;
static bool demoOn = false;

// The hour in progress (real history only)
static uint32_t curHour = 0;
static float acc[HIST_METRICS];
static uint16_t accN[HIST_METRICS];

// The same, saved every few minutes in a small file of its own. After a restart it's picked up
// where it left off, or filed in the history if that hour has passed.
struct Part {
    uint32_t magic, hour;
    uint16_t tankKey[HIST_TANKS];   // so a tank first heard this hour keeps its place
    uint16_t n[HIST_METRICS];
    float sum[HIST_METRICS];
};
static const uint32_t PART_MAGIC = 0x4B485031;   // "KHP1"
static const char *PART_NAME = "/hour.bin";
static const uint32_t PART_MS = 5 * 60 * 1000;
static Part part;             // from before the restart, until the time is known
static uint32_t partAt = 0;   // millis() of the last save

static uint32_t timeBase = 0, timeBaseAt = 0;   // UTC seconds at millis() == timeBaseAt

// Before the time is known: hourly sums by hours since power-on
static const int PEND_H = 72;
static uint32_t pStamp[PEND_H];              // uptime hour + 1; 0 = empty
static float (*pSum)[HIST_METRICS];         // in the large memory (hist_begin)
static uint16_t pN[PEND_H][HIST_METRICS];
static uint32_t up_hour() { return millis() / 3600000UL; }
static uint32_t demoBase = 0, demoBaseAt = 0;

// ---------- calendar ----------

void days_to_ymd(uint32_t days, int &y, int &m, int &d) {
    int32_t z = (int32_t)days + 719468;
    int32_t era = z / 146097;
    uint32_t doe = z - era * 146097;
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t yy = yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = yy + (m <= 2);
}

static uint32_t ymd_to_days(int y, int m, int d) {
    y -= m <= 2;
    int32_t era = y / 400;
    uint32_t yoe = y - era * 400;
    uint32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// ---------- store ----------

static void clear(Store *s) {
    memset(s, 0, sizeof(Store));
    s->magic = MAGIC;
    for (int k = 0; k < HIST_TANKS; k++) s->tankKey[k] = FREE_TANK;
    for (int m = 0; m < HIST_METRICS; m++) {
        for (int i = 0; i < NH; i++) s->hourly[m][i] = HIST_NO_DATA;
        for (int i = 0; i < ND; i++) s->daily[m][i] = HIST_NO_DATA;
    }
}

static Store *alloc_store() {
    Store *s = (Store *)ps_malloc(sizeof(Store));
    if (!s) s = (Store *)malloc(sizeof(Store));
    if (s) clear(s);
    return s;
}

static void save() {
    File f = LittleFS.open(FILE_TMP, "w");
    if (!f) return;
    bool ok = f.write((const uint8_t *)real, sizeof(Store)) == sizeof(Store);
    f.close();
    if (ok) {
        LittleFS.rename(FILE_TMP, FILE_NAME);   // replaces the old one in one step: a power cut leaves one or the other
    }
}

static void save_part() {
    partAt = millis();
    Part p = {};
    p.magic = PART_MAGIC;
    p.hour = curHour;
    memcpy(p.tankKey, real->tankKey, sizeof(p.tankKey));
    memcpy(p.n, accN, sizeof(p.n));
    memcpy(p.sum, acc, sizeof(p.sum));
    bool any = false;
    for (int m = 0; m < HIST_METRICS; m++) any |= accN[m] > 0;
    if (!any) return;
    File f = LittleFS.open(PART_NAME, "w");   // a power cut leaves the old one: it's replaced on closing
    if (!f) return;
    f.write((const uint8_t *)&p, sizeof(p));
    f.close();
}

static void load_part() {
    File f = LittleFS.open(PART_NAME, "r");
    if (!f) return;
    bool ok = f.size() == sizeof(part) && f.read((uint8_t *)&part, sizeof(part)) == sizeof(part) && part.magic == PART_MAGIC;
    f.close();
    if (!ok) { part = {}; return; }
    for (int k = 0; k < HIST_TANKS; k++) if (real->tankKey[k] == FREE_TANK) real->tankKey[k] = part.tankKey[k];
}

void hist_begin() {
    size_t sums = PEND_H * sizeof(*pSum);
    pSum = (float (*)[HIST_METRICS])ps_malloc(sums);
    if (!pSum) return;   // no history then, as if the store below didn't fit
    memset(pSum, 0, sums);
    real = alloc_store();
    if (!real) return;
    File f = LittleFS.open(FILE_NAME, "r");
    if (f) {
        bool ok = f.size() == sizeof(Store) && f.read((uint8_t *)real, sizeof(Store)) == sizeof(Store) && real->magic == MAGIC;
        f.close();
        if (!ok) { clear(real); Log.println("History: saved file not usable, starting afresh"); }
        else Log.println("History loaded");
    }
    load_part();
}

static Store *active() { return demoOn && demo ? demo : real; }

static void place_pending();
static int16_t to_raw(int m, float v);
static void update_day(Store *s, uint32_t day);

void hist_set_time(uint32_t epoch, const char *from) {
    if (epoch < 1700000000UL) return;   // not a real date
    uint32_t now = hist_now();
    // Ignore a source that's only seconds out; take a real correction
    if (now && (int32_t)(epoch - now) < 5 && (int32_t)(now - epoch) < 5) return;
    bool first = !timeBase;
    Log.printf("Time from %s: %lu%s\n", from, (unsigned long)epoch, first ? "" : " (corrected)");
    timeBase = epoch;
    timeBaseAt = millis();
    // Keep the board's clock chip right, so the time survives a power cut with no instruments
    if (strcmp(from, "the clock chip")) board_rtc_write(epoch);
    if (first) place_pending();
    if (first && demoOn) hist_demo(true);   // remake the test history around the real time
}

// Time from the instruments, about once a second. One wrong message at night could look like
// morning and switch the anchor light off, so a change of over a minute has to be repeated,
// with nothing agreeing with the present time, for a minute first.
void hist_bus_time(uint32_t epoch) {
    static uint32_t offset = 0, since = 0, last = 0;
    static bool waiting = false;
    uint32_t now = hist_now(), ms = millis();
    int32_t diff = (int32_t)(epoch - now);
    if (!now || (diff < 60 && diff > -60)) {
        waiting = false;
        hist_set_time(epoch, "NMEA 2000");
        return;
    }
    if (epoch < 1700000000UL) return;   // not a real date
    int32_t moved = (int32_t)(diff - (int32_t)offset);
    if (!waiting || moved > 5 || moved < -5 || ms - last > 30000) {
        waiting = true;
        offset = diff;
        since = ms;
        Log.printf("NMEA 2000 time is %ld s different: waiting to see if it lasts\n", (long)diff);
    }
    last = ms;
    if (ms - since < 60000) return;
    waiting = false;
    hist_set_time(epoch, "NMEA 2000");
}

// The time is now known: put back the hour that was in progress before the restart
static void place_part(uint32_t nowHour) {
    if (part.magic != PART_MAGIC) return;
    uint32_t h = part.hour;
    part.magic = 0;
    if (h == nowHour) {
        for (int m = 0; m < HIST_METRICS; m++) { acc[m] += part.sum[m]; accN[m] += part.n[m]; }
        return;
    }
    int hi = h % NH;
    if (h > nowHour || nowHour - h >= (uint32_t)NH || real->hourStamp[hi] == h + 1) return;   // too old, or in the history already
    real->hourStamp[hi] = h + 1;
    for (int m = 0; m < HIST_METRICS; m++) real->hourly[m][hi] = part.n[m] ? to_raw(m, part.sum[m] / part.n[m]) : HIST_NO_DATA;
    update_day(real, h / 24);
    save();
    Log.println("Readings from before the restart filed under their time");
}

// The time is now known: file the readings kept since power-on under their real hours
static void place_pending() {
    if (!real) return;
    uint32_t nowMs = millis(), nowEpoch = hist_now(), nowHour = nowEpoch / 3600;
    curHour = nowHour;
    memset(acc, 0, sizeof(acc)); memset(accN, 0, sizeof(accN));
    place_part(nowHour);
    bool any = false;
    uint32_t touchedDays[PEND_H]; int nd = 0;
    for (int i = 0; i < PEND_H; i++) {
        if (!pStamp[i]) continue;
        uint32_t u = pStamp[i] - 1;
        uint32_t mid = u * 3600000UL + 1800000UL;           // middle of that hour since power-on
        if (mid > nowMs) mid = u * 3600000UL + (nowMs - u * 3600000UL) / 2;
        uint32_t h = (nowEpoch - (nowMs - mid) / 1000) / 3600;
        for (int m = 0; m < HIST_METRICS; m++) {
            if (!pN[i][m]) continue;
            if (h == nowHour) { acc[m] += pSum[i][m]; accN[m] += pN[i][m]; continue; }
            int hi = h % NH;
            int16_t v = to_raw(m, pSum[i][m] / pN[i][m]);
            if (real->hourStamp[hi] != h + 1) {
                real->hourStamp[hi] = h + 1;
                for (int k = 0; k < HIST_METRICS; k++) real->hourly[k][hi] = HIST_NO_DATA;
            }
            int16_t &slot = real->hourly[m][hi];
            slot = slot == HIST_NO_DATA ? v : (int16_t)((slot + v) / 2);
            any = true;
        }
        if (h != nowHour && nd < PEND_H) touchedDays[nd++] = h / 24;
    }
    memset(pStamp, 0, sizeof(pStamp));
    if (!any) return;
    for (int k = 0; k < nd; k++) update_day(real, touchedDays[k]);
    save();
    Log.println("Readings since power-on filed under their times");
}

uint32_t hist_now() {
    return timeBase ? timeBase + (millis() - timeBaseAt) / 1000 : 0;
}

static uint32_t view_now() {
    if (demoOn) return timeBase ? hist_now() : demoBase + (millis() - demoBaseAt) / 1000;
    return hist_now();
}

int hist_tank_slot(uint8_t type, uint8_t instance) {
    Store *s = active();
    if (!s) return -1;
    uint16_t key = (uint16_t)type << 8 | instance;
    for (int k = 0; k < HIST_TANKS; k++) if (s->tankKey[k] == key) return k;
    for (int k = 0; k < HIST_TANKS; k++) {
        if (s->tankKey[k] == FREE_TANK) { s->tankKey[k] = key; return k; }
    }
    return -1;
}

void hist_sample(int metric, float value) {
    if (demoOn || !real || metric < 0 || metric >= HIST_METRICS || isnan(value)) return;
    if (!hist_now()) {   // no time yet: keep it by hours since power-on
        uint32_t u = up_hour();
        int i = u % PEND_H;
        if (pStamp[i] != u + 1) {
            pStamp[i] = u + 1;
            memset(pSum[i], 0, sizeof(pSum[i]));
            memset(pN[i], 0, sizeof(pN[i]));
        }
        pSum[i][metric] += value;
        pN[i][metric]++;
        return;
    }
    acc[metric] += value;
    accN[metric]++;
}

static int16_t to_raw(int m, float v) {
    float r = roundf(v * HIST_SCALE[m]);
    if (r > 32767) r = 32767;
    if (r < -32767) r = -32767;
    return (int16_t)r;
}

// Recompute a day's mean from its hourly values
static void update_day(Store *s, uint32_t day) {
    int di = day % ND;
    s->dayStamp[di] = day + 1;
    for (int m = 0; m < HIST_METRICS; m++) {
        int32_t sum = 0; int n = 0;
        for (uint32_t h = day * 24; h < day * 24 + 24; h++) {
            int hi = h % NH;
            if (s->hourStamp[hi] != h + 1 || s->hourly[m][hi] == HIST_NO_DATA) continue;
            sum += s->hourly[m][hi]; n++;
        }
        s->daily[m][di] = n ? (int16_t)(sum / n) : HIST_NO_DATA;
    }
}

void hist_loop() {
    // Move the starting point on, so millis() going back to 0 after 49.7 days can't upset the clock
    if (timeBase && millis() - timeBaseAt >= 3600000UL) { timeBase += 3600; timeBaseAt += 3600000UL; }
    uint32_t now = hist_now();
    if (!real || !now) return;
    uint32_t h = now / 3600;
    if (!curHour) { curHour = h; return; }
    if (h < curHour) {   // the clock went back
        curHour = h;
        memset(acc, 0, sizeof(acc)); memset(accN, 0, sizeof(accN));
        return;
    }
    if (h == curHour) {
        if (millis() - partAt >= PART_MS) save_part();
        return;
    }
    // The hour is over: keep its means, update its day and save
    int hi = curHour % NH;
    real->hourStamp[hi] = curHour + 1;
    for (int m = 0; m < HIST_METRICS; m++) real->hourly[m][hi] = accN[m] ? to_raw(m, acc[m] / accN[m]) : HIST_NO_DATA;
    update_day(real, curHour / 24);
    save();
    curHour = h;
    memset(acc, 0, sizeof(acc)); memset(accN, 0, sizeof(accN));
}

// ---------- reading back ----------

static int16_t hour_value(Store *s, int m, uint32_t h, bool isNow) {
    if (isNow && !demoOn) return accN[m] ? to_raw(m, acc[m] / accN[m]) : HIST_NO_DATA;
    int hi = h % NH;
    return s->hourStamp[hi] == h + 1 ? s->hourly[m][hi] : HIST_NO_DATA;
}

// A day's mean, including the hour in progress if it's today
static bool day_sum(Store *s, int m, uint32_t day, uint32_t nowHour, int32_t &sum, int &n) {
    if (day == nowHour / 24) {
        for (uint32_t h = day * 24; h <= nowHour; h++) {
            int16_t v = hour_value(s, m, h, h == nowHour);
            if (v != HIST_NO_DATA) { sum += v; n++; }
        }
        return n > 0;
    }
    int di = day % ND;
    if (s->dayStamp[di] != day + 1 || s->daily[m][di] == HIST_NO_DATA) return false;
    sum += s->daily[m][di]; n++;
    return true;
}

int hist_columns(HistWindow w) { return w == HW_30D ? 30 : w == HW_1Y ? 12 : 24; }

bool hist_series(int m, HistWindow w, int offset, int16_t *out, int count, uint32_t &newest_start) {
    Store *s = active();
    uint32_t now = view_now();
    for (int i = 0; i < count; i++) out[i] = HIST_NO_DATA;
    if (m < 0 || m >= HIST_METRICS) return false;
    if (!now && !demoOn) {
        // No time yet: hours since power-on, for 24 hours only
        newest_start = 0;
        if (w != HW_24H) return false;
        int32_t U = (int32_t)up_hour() - offset;
        for (int i = 0; i < count; i++) {
            int32_t u = U - (count - 1 - i);
            if (u < 0) continue;
            int pi = u % PEND_H;
            if (pStamp[pi] == (uint32_t)u + 1 && pN[pi][m]) out[i] = to_raw(m, pSum[pi][m] / pN[pi][m]);
        }
        return true;
    }
    if (!s || !now) return false;
    uint32_t nowHour = now / 3600, today = now / 86400;

    if (w == HW_24H) {
        uint32_t H = nowHour - offset;
        newest_start = H * 3600;
        for (int i = 0; i < count; i++) {
            uint32_t h = H - (count - 1 - i);
            out[i] = hour_value(s, m, h, h == nowHour);
        }
    } else if (w == HW_30D) {
        uint32_t D = today - offset;
        newest_start = D * 86400;
        for (int i = 0; i < count; i++) {
            int32_t sum = 0; int n = 0;
            if (day_sum(s, m, D - (count - 1 - i), nowHour, sum, n)) out[i] = sum / n;
        }
    } else {
        int y, mo, d;
        days_to_ymd(today, y, mo, d);
        int M = y * 12 + (mo - 1) - offset;
        newest_start = ymd_to_days(M / 12, M % 12 + 1, 1) * 86400;
        for (int i = 0; i < count; i++) {
            int mm = M - (count - 1 - i);
            uint32_t first = ymd_to_days(mm / 12, mm % 12 + 1, 1);
            uint32_t next = ymd_to_days((mm + 1) / 12, (mm + 1) % 12 + 1, 1);
            int32_t sum = 0; int n = 0;
            for (uint32_t day = first; day < next && day <= today; day++) {
                int32_t ds = 0; int dn = 0;
                if (day_sum(s, m, day, nowHour, ds, dn)) { sum += ds / dn; n++; }
            }
            if (n) out[i] = sum / n;
        }
    }
    return true;
}

// ---------- test data ----------

// Made-up but plausible: solar charging by day, a fresh water tank used daily and
// refilled every 5 days, a fuel tank used a little and filled once a month.
static float demo_value(int m, uint32_t t) {
    float hod = (t % 86400) / 3600.0f;
    float day = t / 86400.0f;
    bool sun = hod >= 9 && hod < 17;
    float wobble = sinf(t / 5400.0f) * 0.5f + sinf(day * 1.7f) * 0.5f;
    switch (m) {
        case HM_SOC:   return 72 + 16 * sinf((hod - 11) / 24.0f * 2 * PI) + 4 * wobble;
        case HM_AMPS:  return sun ? 7 + 4 * sinf((hod - 9) / 8 * PI) + wobble : -3.2f + wobble;
        case HM_VOLTS: return sun ? 13.6f + 0.3f * wobble : 12.6f + 0.15f * sinf((hod - 11) / 24.0f * 2 * PI) + 0.1f * wobble;
        case HM_AUX:   return sun ? 13.5f + 0.1f * wobble : 12.72f + 0.03f * wobble;   // starter, charged by day
        case HM_TANK0: return 96 - fmodf(day, 30) * 2.3f;           // fuel
        case HM_TANK0 + 1: return 100 - fmodf(day, 5) * 17.0f;      // fresh water
        default: return NAN;
    }
}

void hist_demo(bool on) {
    demoOn = on;
    if (!on) return;
    if (!demo) demo = alloc_store();
    if (!demo) { demoOn = false; return; }
    clear(demo);
    if (!timeBase) {   // no real time: pretend it's now 18 December 2026, 14:00 UTC
        demoBase = ymd_to_days(2026, 12, 18) * 86400UL + 14 * 3600;
        demoBaseAt = millis();
    }
    demo->tankKey[0] = 0 << 8 | 0;   // fuel, instance 0
    demo->tankKey[1] = 1 << 8 | 0;   // fresh water, instance 0
    uint32_t now = view_now();
    uint32_t nowHour = now / 3600, today = now / 86400;
    for (uint32_t h = nowHour - (NH - 1); h <= nowHour; h++) {
        int hi = h % NH;
        demo->hourStamp[hi] = h + 1;
        for (int m = 0; m < HIST_METRICS; m++) {
            float v = demo_value(m, h * 3600 + 1800);
            demo->hourly[m][hi] = isnan(v) ? HIST_NO_DATA : to_raw(m, v);
        }
    }
    for (uint32_t d = today - (ND - 1); d <= today; d++) {
        int di = d % ND;
        demo->dayStamp[di] = d + 1;
        for (int m = 0; m < HIST_METRICS; m++) {
            float sum = 0; int n = 0;
            for (int k = 0; k < 24; k++) {
                float v = demo_value(m, d * 86400 + k * 3600 + 1800);
                if (!isnan(v)) { sum += v; n++; }
            }
            demo->daily[m][di] = n ? to_raw(m, sum / n) : HIST_NO_DATA;
        }
    }
}

bool hist_demo_on() { return demoOn; }
