// The real history.cpp: what's left of the readings after the power goes off
#include "history.cpp"
static uint32_t T = 5000;
uint32_t millis() { return T; }
uint32_t micros() { return T * 1000; }
#include "clock_stub.inc"

static int bad = 0;
static void ck(const char *what, bool ok) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    bad += !ok;
}
static const uint32_t E = 1797904800u;   // on the hour

// Power off, then on again at time t (0 = the clock isn't known yet)
static void restart(uint32_t t) {
    free(real);
    free(pSum);
    real = nullptr;
    timeBase = curHour = partAt = 0;
    part = {};
    memset(acc, 0, sizeof(acc)); memset(accN, 0, sizeof(accN));
    memset(pStamp, 0, sizeof(pStamp)); memset(pN, 0, sizeof(pN));
    T = 5000;
    hist_begin();
    if (t) hist_set_time(t, "the clock chip");
}
static void run(int minutes, float volts) {
    for (int i = 0; i < minutes * 6; i++) {
        T += 10000;
        if (volts) hist_sample(HM_VOLTS, volts);
        hist_loop();
    }
}
// Volts, this many hours ago; 0 = nothing there
static float volts(int ago) {
    int16_t o[24];
    uint32_t s;
    hist_series(HM_VOLTS, HW_24H, 0, o, 24, s);
    return o[23 - ago] == HIST_NO_DATA ? 0 : o[23 - ago] / 100.0f;
}
static bool near(float a, float b) { return fabsf(a - b) < 0.02f; }

int main() {
    restart(E + 46 * 60);   // 11:46 to 11:54, then off until 15:00
    run(8, 12.8f);
    restart(E + 4 * 3600);
    ck("8 minutes, then off for hours: still in the chart", near(volts(4), 12.8f));
    ck("and nothing in the hours it was off", volts(3) == 0 && volts(1) == 0 && volts(0) == 0);
    restart(E + 4 * 3600 + 60);
    ck("still there after another restart", near(volts(4), 12.8f));

    FSs.clear();
    restart(E);
    run(20, 12.0f);
    restart(E + 21 * 60);
    ck("restart within the hour: carries on", near(volts(0), 12.0f));
    run(20, 13.0f);
    ck("both halves count", near(volts(0), 12.5f));
    run(25, 13.0f);
    float before = volts(1);
    ck("the hour ends with all its readings", before > 12.6f && before < 12.75f);
    restart(E + 3600 + 8 * 60);
    ck("a finished hour isn't changed by a restart", near(volts(1), before));

    FSs.clear();
    restart(E);
    run(10, 12.4f);
    restart(0);   // no clock battery
    run(6, 13.4f);
    hist_bus_time(E + 2 * 3600 + 1800);
    ck("time not known at first: filed once it is", near(volts(2), 12.4f) && near(volts(0), 13.4f));

    FSs.clear();
    restart(E);
    run(10, 12.4f);
    restart(E + 40 * 86400);
    bool none = true;
    for (int i = 0; i < 24; i++) none &= volts(i) == 0;
    ck("older than the hourly history: left out", none);

    FSs.clear();
    restart(E);
    hist_tank_slot(0, 0);
    int water = hist_tank_slot(1, 0);
    run(6, 12.0f);
    restart(E + 7 * 60);
    ck("a new tank keeps its place", water == 1 && hist_tank_slot(1, 0) == 1);

    FSs.clear();
    restart(E);
    run(6, 12.0f);
    FSs["/hour.bin"].resize(20);
    restart(E + 7 * 60);
    ck("a damaged file is ignored", volts(0) == 0);
    return bad;
}
