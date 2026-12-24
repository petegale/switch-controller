// The real history.cpp's clock
#include "history.cpp"
static uint32_t T = 5000;
uint32_t millis() { return T; }
uint32_t micros() { return T * 1000; }
#include "clock_stub.inc"
#ifdef OLD
void hist_bus_time(uint32_t e) { hist_set_time(e, "NMEA 2000"); }
#endif
int main() {
    hist_begin();
    int bad = 0;
    auto ck = [&](bool ok, const char *s, long x) {
        printf("%s  %s: %ld\n", ok ? "PASS" : "FAIL", s, x);
        bad += !ok;
    };
    const uint32_t E = 1797904800u;
    auto real = [&](uint32_t t0) { return E + (T - t0) / 1000; };
    uint32_t t0 = T;
    hist_bus_time(E);
    ck(hist_now() == E, "first time taken at once", hist_now() - E);
    auto secs = [&](int n, long off) {
        for (int i = 0; i < n; i++) {
            T += 1000;
            hist_loop();
            if (off != 99) hist_bus_time(real(t0) + off);
        }
    };
    secs(30, 0);
    hist_bus_time(real(t0) + 5 * 3600);
    ck((long)(hist_now() - real(t0)) == 0, "one wrong message: ignored", (long)(hist_now() - real(t0)));
    for (int i = 0; i < 300; i++) {
        T += 1000;
        hist_loop();
        hist_bus_time(real(t0));
        hist_bus_time(real(t0) + 5 * 3600);
    }
    ck((long)(hist_now() - real(t0)) == 0, "a wrong and a right source together: right one kept", (long)(hist_now() - real(t0)));
    for (int i = 0; i < 300; i++) {
        T += 1000;
        hist_loop();
        hist_bus_time(real(t0) + 3600 + rand() % 40000);
    }
    ck((long)(hist_now() - real(t0)) == 0, "random times: ignored", (long)(hist_now() - real(t0)));
    secs(50, 7200);
    ck((long)(hist_now() - real(t0)) == 0, "steady change, 50 s: not yet", (long)(hist_now() - real(t0)));
    secs(15, 7200);
    ck((long)(hist_now() - real(t0)) == 7200, "after 65 s: taken", (long)(hist_now() - real(t0)));
    secs(1, 7220);
    ck((long)(hist_now() - real(t0)) == 7220, "20 s correction: at once", (long)(hist_now() - real(t0)));
    hist_set_time(real(t0), "the setup page");
    ck((long)(hist_now() - real(t0)) == 0, "from the phone: at once", (long)(hist_now() - real(t0)));
    uint32_t last = hist_now();
    long worst = 0;
    for (int h = 0; h < 24 * 110; h++)
        for (int k = 0; k < 6; k++) {
            T += 600000;
            hist_loop();
            uint32_t n = hist_now();
            worst = max(worst, labs((long)n - (long)last - 600));
            last = n;
        }
    ck(!lost, "hourly saves with a moment when the history was missing", lost);
    ck(worst == 0, "110 days with no time source: biggest jump (s)", worst);
    return bad;
}
