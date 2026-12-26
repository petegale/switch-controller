// The pretend network: up to 4 switch units (devices 0 to 3) and 2 touchscreens (4 and 5), each
// running its own copy of the real firmware, with a clock that runs faster than real time.
//   D[d]            a device: its relays, fuses, what's fed from elsewhere, saved settings
//   run(ms)         let time pass            power(d, on)   a unit's 12 V
//   tap(4, i, on)   touch switch i           st(4, i)       what it shows
//   live(d, c)      is output c live         loss, drop     messages that get lost
//   ck(ok, name)    a check
// Usage: host <folder with su.dylib and sc.dylib> <test> [anything: print the devices' logs]
#include "inc/host.h"
#include <dlfcn.h>
#include <unistd.h>
#include <deque>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
using namespace std;
struct Fr {
    unsigned long id;
    unsigned char len, b[8];
};
static vector<Fr> acks;
static uint32_t firstStatus = 0;
struct Dev {
    void *h = 0;
    bool on = false;
    uint32_t next = 0, stall = 0;
    deque<Fr> rx;
    Store store;
    long room = 1000000;
    bool fsFail = false, i2c = true;
    uint8_t tca[4] = {0, 0xFF, 0, 0xFF};
    bool fuse[8], feed[8];
    uint8_t want = 0;
    uint32_t since[8] = {};
    bool closed[8] = {};
    void (*loop)();
    map<int, int> ui;
    string alert;
    int wakes = 0, beeps = 0;
    bool buzz = false;
};
static Dev D[6];
static uint32_t T = 1000;
static double loss = 0;
static uint32_t epoch0 = 0;
static bool verbose = false;
static int copyN = 0;
static string V;
static function<bool(int, const Fr &)> drop;
struct Ev {
    uint32_t t;
    int dev;
    string s;
};
static vector<Ev> cmds;
static int errs = 0, logsFault = 0;
static vector<string> logs;
EXP uint32_t host_millis() { return T; }
EXP void host_delay(int d, uint32_t m) { D[d].next = max(D[d].next, T + m); }
static unsigned long pgnOf(unsigned long id) {
    unsigned long p = (id >> 8) & 0x3FFFF;
    if (((id >> 16) & 0xFF) < 240) p &= ~0xFFul;
    return p;
}
EXP void host_send(int d, unsigned long id, unsigned char l, const unsigned char *b) {
    Fr f{id, l, {}};
    memcpy(f.b, b, l);
    unsigned long p = pgnOf(id);
    if (p == 127502) cmds.push_back({T, d, ""});
    if (p == 126208 && d < 4) acks.push_back(f);
    if (p == 127501 && d == 0 && !firstStatus) firstStatus = T;
    if (p == 127501)
        for (int i = 0; i < 8; i++)
            if (((b[1 + i / 4] >> (2 * (i % 4))) & 3) == 2) errs++;
    for (int k = 0; k < 6; k++)
        if (k != d && D[k].on) {
            if ((p == 127501 || p == 127502 || p == 61184) && (drand48() < loss || (drop && drop(k, f)))) continue;
            D[k].rx.push_back(f);
            if (D[k].rx.size() > 64) D[k].rx.pop_back();
        }
}
EXP bool host_recv(int d, unsigned long *i, unsigned char *l, unsigned char *b) {
    auto &q = D[d].rx;
    if (q.empty()) return false;
    Fr f = q.front();
    q.pop_front();
    *i = f.id;
    *l = f.len;
    memcpy(b, f.b, 8);
    return true;
}
EXP void host_log(int d, const char *s) {
    string x = "[" + to_string(T) + " dev" + to_string(d) + "] " + s;
    logs.push_back(x);
    if (verbose) {
        printf("   %s%s", x.c_str(), x.back() == '\n' ? "" : "\n");
    }
}
EXP void *host_store(int d) { return &D[d].store; }
EXP bool host_fs_fail(int d) { return D[d].fsFail; }
EXP long host_fs_room(int d) { return D[d].room; }
static int skipI2c = 0;
EXP bool host_i2c_ok(int d) {
    if (d == 0 && skipI2c > 0) {
        skipI2c--;
        return false;
    }
    return D[d].i2c;
}
EXP uint8_t *host_tca(int d) { return D[d].tca; }
static bool live(int d, int c) { return (D[d].closed[c] && D[d].fuse[c]) || D[d].feed[c]; }
EXP bool host_live(int d, int c) { return live(d, c); }
EXP void host_ui(int d, int i, int s) { D[d].ui[i] = s; }
EXP void host_alert(int d, const char *t) { D[d].alert = t; }
EXP uint32_t host_epoch() { return epoch0 ? epoch0 + T / 1000 : 0; }
static string words;
static int bmvA = -1;
EXP void host_words(int d, const char *t) {
    if (d == 4) words = t;
}
EXP int host_bmv(int) { return bmvA; }
static int rtcStop = 0, rstWhy = 1;
EXP int host_rtc(int) { return rtcStop; }
EXP int host_reset(int) { return rstWhy; }
EXP void host_wake(int d) { D[d].wakes++; }
EXP void host_buzz(int d, bool on) {
    D[d].beeps += on;
    D[d].buzz = on;
}
static void start(int d, bool su) {
    Dev &v = D[d];
    string src = V + (su ? "/su.dylib" : "/sc.dylib"),
           dst = V + "/run" + to_string(getpid()) + "_" + to_string(copyN++) + ".dylib";
    system(("cp " + src + " " + dst).c_str());
    v.h = dlopen(dst.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!v.h) {
        puts(dlerror());
        exit(100);
    }
    unlink(dst.c_str());
    *(int *)dlsym(v.h, "DEV") = d;
    v.loop = (void (*)())dlsym(v.h, "dev_loop");
    v.rx.clear();
    v.next = 0;
    v.on = true;
    ((void (*)())dlsym(v.h, "dev_setup"))();
}
template <class F> F sy(int d, const char *n) { return (F)dlsym(D[d].h, n); }
static void run(uint32_t ms) {
    for (uint32_t e = T + ms; (int32_t)(e - T) > 0; T++) {
        for (int d = 0; d < 6; d++) {
            Dev &v = D[d];
            if (d < 4) {
                uint8_t w = v.tca[3] == 0 ? v.tca[1] : 0;
                for (int c = 0; c < 8; c++) {
                    bool b = w >> c & 1;
                    if (b == v.closed[c])
                        v.since[c] = T;
                    else if (T - v.since[c] >= 8)
                        v.closed[c] = b;
                }
            }
            if (v.on && T >= v.next) {
                v.next = T + 1;
                v.loop();
                if (d >= 4) {
                    uint32_t s = drand48() < 0.1 ? rand() % 120 : rand() % 4;
                    v.next += s;
                }
            }
        }
    }
}
static void power(int d, bool on) {
    Dev &v = D[d];
    if (!on) {
        v.on = false;
        v.tca[1] = 0xFF;
        v.tca[3] = 0xFF;
        for (auto &c : v.closed) c = false;
    } else
        start(d, true);
}
static void tap(int d, int i, bool on) { sy<void (*)(int, bool)>(d, "sc_tap")(i, on); }
static int st(int d, int i) { return sy<int (*)(int)>(d, "sc_state")(i); }
static bool apply(int d, const char *j) { return sy<bool (*)(const char *)>(d, "sc_apply")(j); }
static const char *SN[] = {"OFF", "ON", "FAULT", "OFF_FAULT", "NOSIGNAL", "DUPLICATE", "BYPASS", "NOCHANNEL"};
static int pass = 0, failn = 0;
static void ck(bool ok, const char *n, string x = "") {
    printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", n, x.empty() ? "" : ": ", x.c_str());
    ok ? pass++ : failn++;
}
static string L(const char *names, const char *extra1 = "") {
    string s = "{\"title\":\"K\",\"circuits\":[";
    const char *nm[] = {"A1", "A2", "A3", "A4", "B1", "B2", "B3", "B4"};
    for (int i = 0; i < 8; i++) {
        s += string(i ? "," : "") + "{\"name\":\"" + names + nm[i] + "\",\"unit\":" + to_string(i < 4 ? 1 : 2) +
             ",\"ch\":" + to_string(i % 4 + 1);
        if (i == 0) s += extra1;
        s += "}";
    }
    return s + "]}";
}
static int hasLog(const char *k) {
    int n = 0;
    for (auto &l : logs) n += l.find(k) != string::npos;
    return n;
}
int main(int a, char **v) {
    V = v[1];
    srand(3);
    srand48(3);
    string t = v[2];
    if (a > 3) verbose = true;
    for (int d = 0; d < 4; d++)
        for (int c = 0; c < 8; c++) D[d].fuse[c] = true, D[d].feed[c] = false;
    auto up = [&] {
        start(0, true);
        start(1, true);
        start(4, false);
        run(12000);
    };
    if (t == "basic") {
        up();
        ck(apply(4, L("").c_str()), "layout saved");
        run(2500);
        errs = 0;
        logs.clear();
        int wrong = 0;
        for (int k = 0; k < 1500; k++) {
            int i = rand() % 8;
            bool on = rand() % 2;
            tap(4, i, on);
            run(200 + rand() % 300);
            if (st(4, i) != on || live(i < 4 ? 0 : 1, i % 4) != on) wrong++;
        }
        ck(!wrong, "1500 taps all switch and show right", "wrong " + to_string(wrong));
        ck(!errs, "no false faults sent", "Error statuses " + to_string(errs));
        tap(4, 0, true);
        tap(4, 5, true);
        run(1000);
        errs = 0;
        int w0 = D[4].wakes;
        for (int k = 0; k < 200; k++) {
            D[0].fuse[0] = false;
            run(60 + rand() % 300);
            D[0].fuse[0] = true;
            run(500 + rand() % 50);
        }
        ck(!errs, "200 supply dips of 60-360 ms: no false faults", to_string(errs));
        uint32_t t0 = T;
        D[0].fuse[0] = false;
        while (st(4, 0) != 2 && T - t0 < 5000) run(1);
        ck(T - t0 > 450 && T - t0 < 900, "blown fuse shown", to_string(T - t0) + " ms");
        run(300);
        char b[300];
        sy<void (*)(int, char *, int)>(4, "sc_detail")(0, b, 300);
        ck(strstr(b, "Lost power"), "reason", b);
        sy<void (*)(int)>(4, "sc_reset")(0);
        run(3000);
        ck(st(4, 0) == 0, "fault reset switches it off and clears", SN[st(4, 0)]);
        D[0].fuse[0] = true;
        D[0].tca[1] = D[0].tca[1];
        power(1, false);
        run(12000);
        ck(st(4, 5) == 4, "unit off: no signal", SN[st(4, 5)]);
        power(1, true);
        run(4000);
        ck(st(4, 5) == 1 && live(1, 1), "unit back: circuit restored on");
        D[1].on = false;
        run(300);
        start(1, true);
        run(2500);
        ck(st(4, 5) == 1 && live(1, 1), "processor restart: relay kept on");
    }
    if (t == "loss") {
        up();
        apply(4, L("").c_str());
        run(2500);
        loss = 0.2;
        int miss = 0, late = 0, disagree = 0;
        for (int k = 0; k < 1500; k++) {
            int i = rand() % 8;
            int u = i < 4 ? 0 : 1;
            bool on = !live(u, i % 4);
            cmds.clear();
            uint32_t t0 = T;
            tap(4, i, on);
            run(1600);
            if (live(u, i % 4) != on) miss++;
            size_t n = 0;
            for (auto &c : cmds)
                if (c.t - t0 > 1500) late++;
            run(2500 + rand() % 7);
        }
        char x[99];
        snprintf(x, 99, "%d of 1500 taps lost", miss);
        ck(miss < 30, "taps with 1 in 5 messages lost", x);
        ck(!late, "no command sent after the button would go back", to_string(late));
        loss = 0;
        run(4500);
        for (int i = 0; i < 8; i++) disagree += st(4, i) != live(i < 4 ? 0 : 1, i % 4);
        ck(!disagree, "screen agrees with relays afterwards");
        tap(4, 0, true);
        run(100);
        tap(4, 0, false);
        run(100);
        tap(4, 0, true);
        run(60);
        tap(4, 0, false);
        run(3000);
        ck(!live(0, 0) && st(4, 0) == 0, "quick on/off/on/off ends off");
        D[0].feed[2] = true;
        run(1500);
        cmds.clear();
        tap(4, 2, false);
        run(5000);
        ck(cmds.size() <= 3 && st(4, 2) == 6, "bypassed circuit: tries stop", to_string(cmds.size()));
    }
    if (t == "timer") {
        up();
        apply(4, L("", ",\"timer\":1").c_str());
        run(2500);
        int early = 0;
        for (int k = 0; k < 6000; k++) {
            tap(4, 0, true);
            run(100 + rand() % 30);
            if (!live(0, 0)) early++;
            tap(4, 0, false);
            run(100 + rand() % 30);
        }
        char x[99];
        snprintf(x, 99, "%d of 6000 switch-ons went straight off", early);
        ck(!early, "auto-off timer never fires early", x);
        tap(4, 0, true);
        uint32_t t0 = T;
        run(300);
        while (live(0, 0) && T - t0 < 90000) run(1);
        ck(T - t0 > 59900 && T - t0 < 62000, "1 minute timer", to_string(T - t0) + " ms");
    }
    if (t == "board") {
        up();
        string j = "{\"title\":\"K\",\"circuits\":[{\"name\":\"A\",\"unit\":1,\"ch\":1,\"off\":[\"2.1\"]},{\"name\":\"C\","
                   "\"unit\":1,\"ch\":2},{\"name\":\"B\",\"unit\":2,\"ch\":1}]}";
        apply(4, j.c_str());
        run(2500);
        tap(4, 2, true);
        tap(4, 1, true);
        run(3000);
        power(0, false);
        D[0].i2c = false;
        run(3000);
        power(0, true);
        run(6000);
        ck(live(1, 0), "relay board dead on unit 1: unit 2's circuit stays on");
        ck(st(4, 0) == 2, "unit 1 shown as fault", SN[st(4, 0)]);
        char b[300];
        sy<void (*)(int, char *, int)>(4, "sc_detail")(0, b, 300);
        ck(strstr(b, "Relay board"), "reason", b);
        static char js[9000];
        sy<void (*)(char *, int)>(4, "sc_json")(js, 9000);
        ck(strstr(js, "\"fault\",\"fault\",\"fault\""), "setup page still lists its channels");
        D[0].i2c = true;
        run(5000);
        ck(live(0, 1) && st(4, 1) == 1 && live(1, 0), "relay board back: relays restored, no rules run",
           string(SN[st(4, 0)]) + " " + SN[st(4, 1)]);
        tap(4, 0, true);
        run(3000);
        ck(live(0, 0) && !live(1, 0) && st(4, 0) == 1, "the rule still works when it really comes on");
        loss = 0.3;
        int bad = 0, skip = 0, n = 0;
        for (int k = 0; k < 600; k++) {
            tap(4, 0, false);
            tap(4, 2, true);
            run(3000);
            if (!live(1, 0) || live(0, 0) || st(4, 0) != 0 || st(4, 2) != 1) {
                skip++;
                continue;
            }
            tap(4, 0, true);
            run(18000);
            if (!live(0, 0)) continue;
            n++;
            if (live(0, 0) && live(1, 0)) bad++;
        }
        ck(bad * 50 <= n, "rule with 3 in 10 messages lost", to_string(bad) + " of " + to_string(n) + " missed");
    }
    if (t == "clock") {
        auto &A = D[4].alert;
        auto js = [&] {
            static char b[9000];
            sy<void (*)(char *, int)>(4, "sc_json")(b, 9000);
            return string(b);
        };
        auto bad = [&] { return js().find("\"clockbatt\":true") != string::npos; };
        auto re = [&](int stop, int why) {
            rtcStop = stop;
            rstWhy = why;
            D[4].on = false;
            start(4, false);
            run(500);
        };
        epoch0 = 0;
        up();
        run(20000);
        ck(A == "", "no circuit uses sunrise: no warning", A);
        apply(4, L("", ",\"suntimer\":true").c_str());
        run(1500);
        ck(A.find("Time not set") != string::npos, "no time: warned", A);
        ck(A[0] == '?', "in orange", A);
        epoch0 = 1797897600u;
        run(1500);
        ck(A.find("No position") != string::npos, "time but no position: warned", A);
        sy<void (*)(double, double)>(4, "sc_pos")(50.8, -1.3);
        run(1500);
        ck(A == "", "both known: clears", A);
        power(0, false);
        run(15000);
        epoch0 = 0;
        run(1500);
        ck(A.find("No signal") != string::npos, "a lost unit comes first", A);
        power(0, true);
        run(4000);
        epoch0 = 1797897600u;
        ck(!bad(), "battery fine: no note");
        re(1, 1);
        ck(bad(), "clock stopped at power-up: note");
        re(0, 3);
        ck(bad(), "restart without a power cut: note stays");
        re(-1, 1);
        ck(bad(), "chip not answering: unchanged");
        re(0, 1);
        ck(!bad(), "power-up with a good battery: clears");
        re(-1, 1);
        ck(!bad(), "chip not answering: still clear");
        re(1, 9);
        ck(bad(), "supply dip with no battery: note");
    }
    if (t == "alerts") {
        auto &A = D[4].alert;
        auto dis = [&] { sy<void (*)()>(4, "sc_dismiss")(); };
        auto has = [&](const char *x) { return A.find(x) != string::npos; };
        up();
        run(20000);
        ck(A == "" && words == "", "all well: nothing", A);
        int LV = sy<int (*)()>(4, "sc_lowv")(), LS = sy<int (*)()>(4, "sc_lowsoc")();
        bmvA = 0;
        run(1000);
        int w0 = D[4].wakes;
        bmvA = LV;
        run(700);
        ck(A == "!Battery: low voltage" && words == "Battery: low voltage", "battery alarm: listed, in words", A + " / " + words);
        ck(D[4].wakes > w0, "and wakes the screen");
        run(8000);
        ck(words != "", "words still there after 8.7 s");
        run(2500);
        ck(words == "" && has("!Battery"), "gone after 11 s, still listed");
        w0 = D[4].wakes;
        dis();
        run(1500);
        ck(A == "~Battery: low voltage" && words == "", "dismissed: grey, still listed", A);
        run(60000);
        ck(A == "~Battery: low voltage" && words == "", "stays dismissed", A);
        bmvA = -1;
        run(20000);
        ck(A == "", "Bluetooth lost: not listed", A);
        bmvA = LV;
        run(1500);
        ck(A == "~Battery: low voltage" && words == "" && D[4].wakes == w0, "Bluetooth back: still dismissed, no wake", A);
        bmvA = LV | LS;
        run(1500);
        ck(A[0] == '!' && has("low state of charge") && words != "", "a second battery alarm: red again", A);
        dis();
        bmvA = 0;
        run(1500);
        ck(A == "", "cleared: goes by itself", A);
        bmvA = LV;
        run(1500);
        ck(A == "!Battery: low voltage" && words != "", "happens again: red again", A);
        bmvA = 0;
        run(700);
        ck(words == "", "put right within 10 s: words go too");
        power(1, false);
        run(15000);
        ck(A == "!No signal from unit 2", "unit 2 lost", A);
        dis();
        run(1000);
        power(0, false);
        run(15000);
        ck(has("No switch units present") && A[0] == '!', "unit 1 lost as well: red again", A);
        bmvA = LV;
        run(1000);
        ck(A == "!No switch units present;!Battery: low voltage", "two at once, in order", A);
        dis();
        run(500);
        ck(A == "~No switch units present;~Battery: low voltage", "dismiss all does both", A);
        power(0, true);
        run(5000);
        ck(A.find("~No signal from unit 2") == 0, "unit 1 back: unit 2 stays dismissed", A);
        power(0, false);
        run(15000);
        ck(A[0] == '!', "unit 1 lost again: red", A);
        dis();
        bmvA = -1;
        run(500);
        power(0, true);
        power(1, true);
        run(5000);
        bmvA = LV | LS;
        run(600);
        bmvA = -1;
        run(600);
        dis();
        bmvA = LV | LS;
        run(700);
        ck(A[0] == '!', "alarm not on the list can't be dismissed", A);
        D[4].on = false;
        start(4, false);
        for (int q = 0; q < 8; q++) {
            run(250);
        }
        ck(A[0] == '!' && words != "", "after a restart: red again, in words", A + " / " + words);
        auto cmd = [&](const char *c) { sy<void (*)(const char *)>(4, "sc_cmd")(c); };
        bmvA = 0;
        run(1000);
        cmd("test on");
        run(1000);
        ck(A == "?Test data showing" && words == "Test data showing", "test data on: listed, in words", A);
        dis();
        run(500);
        ck(A == "~Test data showing", "dismissed: still listed", A);
        D[4].on = false;
        start(4, false);
        run(1500);
        ck(A == "?Test data showing" && words != "", "still on after a restart: red again", A);
        bmvA = LV;
        run(1000);
        ck(A == "!Battery: low voltage;?Test data showing", "red first, then orange", A);
        bmvA = 0;
        cmd("test off");
        run(1000);
        ck(A == "" && words == "", "test data off: goes", A);
    }
    if (t == "units") {
        auto &A = D[4].alert;
        start(4, false);
        run(8000);
        ck(st(4, 0) == 0 && A == "", "first 8 s: no alarm yet", A);
        run(4000);
        bool all = true;
        for (int i = 0; i < sy<int (*)()>(4, "sc_n")(); i++) all &= st(4, i) == 4;
        ck(all && A == "!No switch units present" && words == "No switch units present",
           "none heard: one alert, every button marked", A);
        start(1, true);
        run(3000);
        ck(A.find("No signal from unit 1") != string::npos && A.find("present") == string::npos,
           "unit 2 arrives: names the missing one", A);
        start(0, true);
        run(3000);
        ck(A == "", "both here: clear", A);
        ck(st(4, 0) == 0, "buttons back to off");
        apply(4, "{\"title\":\"K\",\"circuits\":[{\"name\":\"A\",\"unit\":1,\"ch\":1},{\"name\":\"B\",\"unit\":1,\"ch\":20},{"
                 "\"name\":\"C\",\"unit\":7,\"ch\":1}]}");
        run(3000);
        ck(st(4, 1) == 7, "channel the unit hasn't got: its own mark", to_string(st(4, 1)));
        char b[300];
        sy<void (*)(int, char *, int)>(4, "sc_detail")(1, b, 300);
        ck(strstr(b, "no channel 20"), "its card says so", b);
        ck(st(4, 2) == 4 && A == "!No signal from unit 7", "a wrong unit number: named, not 'none present'", A);
    }
    if (t == "sun") {
        epoch0 = 1797897600u + 3 * 3600;
        up();
        apply(4, L("", ",\"suntimer\":true").c_str());
        auto pos = sy<void (*)(double, double)>(4, "sc_pos");
        auto lat = sy<float (*)()>(4, "sc_lat");
        pos(0, 0);
        ck(lat() != 0, "0,0 ignored with no position yet", to_string(lat()));
        pos(50.8, -1.3);
        pos(0, 0);
        ck(lat() > 50, "0,0 ignored after a real one", to_string(lat()));
        tap(4, 0, true);
        run(3000);
        epoch0 = 1797897600u + 7 * 3600 - T / 1000;
        run(5000);
        ck(live(0, 0), "07:00, still dark: light on");
        power(0, false);
        D[0].i2c = false;
        run(1000);
        power(0, true);
        run(3000);
        epoch0 = 1797897600u + 8 * 3600 + 50 * 60 - T / 1000;
        run(6000);
        D[0].i2c = true;
        run(9000);
        ck(!live(0, 0), "relay board failed over sunrise: light goes off once it's back");
        D[4].on = false;
        float z = 0;
        memcpy(&D[4].store["p:panel:lat"][0], &z, 4);
        memcpy(&D[4].store["p:panel:lon"][0], &z, 4);
        start(4, false);
        run(500);
        ck(sy<float (*)()>(4, "sc_lat")() != 0, "0,0 saved by older firmware is dropped");
    }
    if (t == "keep") {   // "Leave it on"
        const uint32_t day = 1797897600u;
        auto at = [&](int d, int h, int m) { epoch0 = day + d * 86400 + h * 3600 + m * 60 - T / 1000; run(3000); };
        // Run through the switch-off, about 08:35. Jumping past it would look like switching on by hand after it
        auto sunrise = [&](int d) { at(d, 8, 32); run(400000); };
        auto keep = [&](int i) { return sy<bool (*)(int)>(4, "sc_keep")(i); };   // false if there was nothing to tap
        auto goes = [&](int i) { return sy<uint32_t (*)(int)>(4, "sc_goes_off")(i); };
        auto card = [&] {
            static char b[300];
            sy<void (*)(int, char *, int)>(4, "sc_detail")(0, b, 300);
            return string(b);
        };
        auto restart = [&] {
            D[4].on = false;
            start(4, false);
            run(5000);
        };
        up();
        apply(4, L("", ",\"suntimer\":true").c_str());
        run(2500);
        tap(4, 0, true);
        run(3000);
        ck(!keep(0) && card().find("Switches off") == string::npos, "no time or position: nothing to tap", card());
        sy<void (*)(double, double)>(4, "sc_pos")(50.8, -1.3);
        at(0, 20, 0);
        ck(goes(0) && card().find("Switches off at 08:") != string::npos, "on at dusk: card gives the time", card());
        ck(!keep(1), "a circuit not set up for it: nothing to tap");
        sunrise(1);
        ck(!live(0, 0), "normal night: off after sunrise");
        ck(!keep(0) && card().find("Switches off") == string::npos, "off: nothing to tap", card());

        at(1, 20, 0);
        tap(4, 0, true);
        run(3000);
        ck(keep(0) && !goes(0) && card().find("Switches off") == string::npos, "left on: no time on the switch or its card", card());
        restart();
        at(2, 3, 0);
        ck(!goes(0), "screen restarted in the night: still left on");
        power(0, false);
        run(15000);
        power(0, true);
        run(5000);
        ck(live(0, 0) && !goes(0), "unit lost power in the night: still left on");
        sunrise(2);
        ck(live(0, 0), "stays on after sunrise");
        sunrise(3);
        ck(live(0, 0), "and after the next one");
        tap(4, 0, false);
        run(3000);
        at(3, 20, 0);
        tap(4, 0, true);
        run(3000);
        ck(goes(0), "off and on again: back to normal");
        sunrise(4);
        ck(!live(0, 0), "and goes off after sunrise");

        at(4, 20, 0);
        tap(4, 0, true);
        run(3000);
        keep(0);
        tap(4, 0, false);
        run(150);
        tap(4, 0, true);
        run(3000);
        ck(live(0, 0) && goes(0), "a quick off and on counts too");
        keep(0);
        ck(!goes(0), "left on again");
        start(5, false);   // stands in for the chartplotter
        run(5000);
        auto plot = [&](bool on) { sy<void (*)(int, int, int, bool)>(5, "sc_plotter")(sy<int (*)()>(0, "su_addr")(), 1, 1, on); };
        plot(false);
        run(3000);
        ck(!live(0, 0), "switched off from a chartplotter");
        plot(true);
        run(3000);
        ck(live(0, 0) && goes(0), "and on again: back to normal");
        keep(0);
        D[4].on = false;
        run(1000);
        plot(false);
        run(1000);
        start(4, false);
        run(5000);
        ck(!live(0, 0), "switched off while the screen had no power");
        tap(4, 0, true);
        run(3000);
        ck(goes(0), "then on: back to normal");
    }
    if (t == "night") {   // night mode by itself. 21 December, Solent: sunset 16:03, sunrise 08:05
        const uint32_t day = 1797897600u;
        const int LI = 0, DA = 1, NI = 2;
        auto at = [&](int d, int h, int m) { epoch0 = day + d * 86400 + h * 3600 + m * 60 - T / 1000; run(2000); };
        auto mode = [&] { return sy<int (*)()>(4, "sc_mode")(); };
        auto pick = [&](int m) { sy<void (*)(int)>(4, "sc_pick")(m); };
        auto pos = [&](double a, double o) { sy<void (*)(double, double)>(4, "sc_pos")(a, o); run(1500); };
        auto is = [&](int m, const char *what) { ck(mode() == m, what, to_string(mode())); };
        auto off = [&] { D[4].on = false; run(500); };
        auto on = [&] { start(4, false); };   // no run: the colours it starts in
        up();
        is(LI, "no time or position: stays Light");
        at(0, 12, 0);
        pos(50.8, -1.3);
        is(LI, "noon: Light");
        at(0, 16, 20);
        is(LI, "just after sunset: still Light");
        at(0, 16, 45);
        is(NI, "dark: Night by itself");
        at(1, 7, 50);
        is(NI, "before sunrise: still Night");
        at(1, 8, 15);
        is(LI, "sun up: Light again");
        pick(DA);
        at(1, 17, 0);
        is(NI, "from Dark: Night");
        at(2, 9, 0);
        is(DA, "and back to Dark");
        at(2, 17, 0);
        pick(LI);
        at(2, 23, 0);
        is(LI, "changed to Light by hand at night: stays");
        off(); on();
        is(LI, "through a restart too");
        pos(51.2, -2.5);
        is(LI, "and as the boat moves");
        at(3, 9, 0);
        is(LI, "still Light after sunrise");
        at(3, 17, 0);
        is(NI, "the next evening: Night again");
        at(4, 12, 0);
        pick(NI);
        at(4, 15, 0);
        is(NI, "Night by hand in the day: stays");
        at(5, 9, 0);
        is(LI, "but only until sunrise");
        off();
        epoch0 = day + 5 * 86400 + 20 * 3600 - T / 1000;
        on();
        is(NI, "turned on in the dark: starts in Night, no white flash");
        off();
        epoch0 = day + 9 * 86400 + 12 * 3600 - T / 1000;
        on();
        is(LI, "turned on by day, days later: starts in Light");
        sy<void (*)(int)>(4, "sc_busy")(1);
        at(9, 17, 0);
        is(LI, "a chart open at dusk: waits");
        sy<void (*)(int)>(4, "sc_busy")(0);
        run(1500);
        is(NI, "chart closed: Night");
        at(400, 12, 0);
        at(10, 12, 0);
        at(10, 17, 0);
        is(NI, "a clock that was a year ahead doesn't stop it");
        at(11, 12, 0);
        sy<void (*)(bool)>(4, "sc_auto")(false);
        at(11, 17, 0);
        is(LI, "turned off on the setup page: stays Light");
        off(); on();
        at(12, 20, 0);
        is(LI, "still off after a restart");
        sy<void (*)(bool)>(4, "sc_auto")(true);
        run(1500);
        is(NI, "turned on again in the dark: Night");
        at(182, 12, 0);
        pos(67.5, 15);   // Norway, June
        at(183, 0, 30);
        is(LI, "midnight sun: never Night");
        pos(64.5, -20);   // Iceland: sets about 00:00, up again about 03:00
        int nights = 0, wrong = 0;
        for (int h = 0; h < 48; h++) { at(184 + h / 24, h % 24, 0); if (mode() == NI) { nights++; if (h % 24 > 4) wrong++; } }
        ck(!wrong, "short summer nights: never red by day", to_string(nights) + " h of night in 2 days");
    }
    if (t == "layout") {
        start(0, true);
        start(1, true);
        start(4, false);
        auto nm = [&](int i) { return string(sy<const char *(*)(int)>(4, "sc_name")(i)); };
        ck(nm(0) == "Nav" && D[4].alert == "", "new screen: default names, no warning", nm(0));
        run(12000);
        string one = L("Old");
        apply(4, one.c_str());
        run(1500);
        string two = "{\"title\":\"K\",\"circuits\":[{\"name\":\"New\",\"unit\":2,\"ch\":4}]}";
        D[4].fsFail = true;
        ck(!apply(4, two.c_str()), "save failure is reported");
        ck(nm(0) == "OldA1", "buttons and circuits still match", nm(0));
        tap(4, 0, true);
        run(1000);
        ck(live(0, 0) && !live(1, 3), "the button switches what it says");
        D[4].fsFail = false;
        D[4].room = 40;
        ck(!apply(4, two.c_str()) && nm(0) == "OldA1", "memory full halfway: reported, old layout kept", nm(0));
        D[4].room = 1000000;
        D[4].on = false;
        start(4, false);
        run(500);
        ck(nm(0) == "OldA1" && D[4].alert.find("Layout") == string::npos, "and the saved one is whole", nm(0));
        auto rev = sy<uint32_t (*)()>(4, "sc_rev");
        auto save = [&](const string &j, uint32_t r) {
            return sy<int (*)(const char *, uint32_t)>(4, "sc_apply_rev")(j.c_str(), r);
        };
        uint32_t r0 = rev();
        ck(save(L("Phone1"), r0) == 1 && rev() != r0, "first phone saves");
        ck(save(L("Phone2"), r0) == 2 && nm(0) == "Phone1A1", "second phone, out of date: refused", nm(0));
        ck(save(L("Phone2"), rev()) == 1 && nm(0) == "Phone2A1", "after reading the new one: saves", nm(0));
        apply(4, one.c_str());
        ck(rev() == r0, "same layout, same number");
        int odd = 0;
        for (const char *r : {"2.1x", "2.1<b>", " 2.1", "2.1.1", "-2.1", "2", "999.1", "2.0", "2.29", ""}) {
            string j = "{\"circuits\":[{\"name\":\"A\",\"unit\":1,\"ch\":1,\"off\":[\"" + string(r) +
                       "\"]},{\"name\":\"B\",\"unit\":2,\"ch\":1}]}";
            if (apply(4, j.c_str())) {
                static char b[9000];
                sy<void (*)(char *, int)>(4, "sc_json")(b, 9000);
                const char *c = strstr(b, "\"off\":[");
                if (c && c[7] != ']') odd++;
            }
        }
        ck(!odd, "rules with odd text in them: not kept", to_string(odd));
        apply(4, one.c_str());
        ck(apply(4, two.c_str()) && nm(0) == "New", "saves once memory works");
        auto re = [&] {
            D[4].on = false;
            start(4, false);
            run(2000);
        };
        re();
        ck(nm(0) == "New" && D[4].alert == "", "restart: layout kept");
        D[4].store["f:/panel.json"] = "{\"ti";
        re();
        ck(nm(0) == "OldA1", "damaged file: the backup loads", nm(0));
        auto sv = D[4].store;
        D[4].store["f:/panel.bak"] = "x";
        re();
        ck(nm(0) == "Unit 1.1" && D[4].alert.find("Layout lost") != string::npos, "both damaged: channel numbers and a warning",
           nm(0) + ", " + D[4].alert);
        D[4].store.erase("f:/panel.json");
        D[4].store.erase("f:/panel.bak");
        re();
        re();
        ck(nm(0) == "Unit 1.1" && D[4].alert.find("Layout lost") != string::npos, "files gone, second restart: still warned",
           nm(0));
        ck(apply(4, one.c_str()), "load backup");
        run(1000);
        ck(D[4].alert == "" && nm(0) == "OldA1", "warning clears");
    }
    if (t == "bypass") {
        up();
        apply(4, L("").c_str());
        run(2500);
        D[0].feed[0] = true;
        run(1500);
        ck(st(4, 0) == 6, "bypass shown", SN[st(4, 0)]);
        run(25000);
        ck(st(4, 0) == 6, "still shown while it lasts", SN[st(4, 0)]);
        drop = [](int k, const Fr &f) { return k == 4 && pgnOf(f.id) == 61184; };
        D[0].feed[0] = false;
        tap(4, 0, true);
        run(14000);
        ck(st(4, 0) == 1, "all-clear lost: back to ON by itself", SN[st(4, 0)]);
        drop = nullptr;
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        run(6000);
        ck(st(4, 0) == 5, "second unit with the same ID: clash shown", SN[st(4, 0)]);
        D[2].on = false;
        run(16000);
        ck(st(4, 0) == 1, "clash clears", SN[st(4, 0)]);
    }
    if (t == "live") {
        up();
        string j = "{\"title\":\"K\",\"circuits\":[{\"name\":\"Nav\",\"unit\":1,\"ch\":1,\"off\":[\"2.1\"]},{\"name\":\"Anchor\","
                   "\"unit\":2,\"ch\":1,\"off\":[\"1.1\"]}]}";
        apply(4, j.c_str());
        run(2500);
        tap(4, 1, true);
        run(4000);
        tap(4, 0, true);
        uint32_t t0 = T;
        while (live(1, 0) && T - t0 < 9000) run(1);
        ck(live(0, 0) && T - t0 > 1000 && T - t0 < 4000, "new light comes on: the other goes off after",
           to_string(T - t0) + " ms");
        run(1000);
        tap(4, 1, true);
        run(5000);
        ck(live(1, 0) && !live(0, 0), "and the other way round");
        D[0].fuse[0] = false;
        cmds.clear();
        tap(4, 0, true);
        run(20000);
        ck(live(1, 0) && st(4, 0) == 2, "new light's fuse is blown: the other stays on", SN[st(4, 0)]);
        D[0].fuse[0] = true;
        run(5000);
        ck(live(0, 0) && !live(1, 0), "fuse replaced: now it goes off");
        tap(4, 0, false);
        run(1500);
        tap(4, 1, true);
        run(4000);
        D[0].fuse[0] = false;
        tap(4, 0, true);
        run(5000);
        tap(4, 0, false);
        run(3000);
        D[0].fuse[0] = true;
        run(5000);
        ck(live(1, 0) && !live(0, 0), "faulty one switched off again: nothing happens later");
        tap(4, 0, true);
        run(700);
        tap(4, 1, false);
        run(100);
        tap(4, 1, true);
        run(8000);
        ck(live(1, 0) && !live(0, 0), "both tapped quickly: the last tap wins");
        int dark = 0;
        for (int k = 0; k < 300; k++) {
            tap(4, 0, false);
            tap(4, 1, true);
            run(4000);
            if (!live(1, 0)) continue;
            D[0].fuse[0] = false;
            loss = 0.3;
            tap(4, 0, true);
            run(9000);
            loss = 0;
            if (!live(1, 0)) dark++;
            tap(4, 0, false);
            run(1500);
            D[0].fuse[0] = true;
            run(1500);
        }
        ck(!dark, "blown fuse with 3 in 10 messages lost, 300 times: never both dark", to_string(dark));
        int both = 0;
        for (int k = 0; k < 60; k++) {
            tap(4, 0, false);
            tap(4, 1, true);
            run(4500);
            int d = 0;
            for (int q = 0; q < 4; q++) {
                D[0].fuse[0] = false;
                tap(4, 0, true);
                run(100 + rand() % 900);
                D[0].fuse[0] = true;
                run(rand() % 400);
                D[0].fuse[0] = false;
                run(3000);
                d += !live(1, 0) && !live(0, 0);
                tap(4, 0, false);
                run(1200);
            }
            both += d;
            D[0].fuse[0] = true;
        }
        ck(both == 0, "flickering connection: never both dark", to_string(both));
    }
    if (t == "failed") {
        auto &A = D[4].alert;
        up();
        string j = "{\"title\":\"K\",\"circuits\":[{\"name\":\"Nav\",\"unit\":1,\"ch\":1,\"off\":[\"2.1\"]},{\"name\":\"Anchor\","
                   "\"unit\":2,\"ch\":1}]}";
        apply(4, j.c_str());
        run(2500);
        auto lost = [](int k, const Fr &f) { return k == 1 && pgnOf(f.id) == 127502; };
        tap(4, 1, true);
        run(1000);
        drop = lost;
        tap(4, 0, true);
        run(3000);
        ck(A == "", "rule still trying: no alert yet", A);
        run(9000);
        ck(A == "!Rule didn't work: Anchor still on" && live(1, 0), "rule never got through: red alert", A);
        int w0 = D[4].wakes;
        run(20000);
        ck(D[4].wakes == w0 && A[0] == '!', "stays, and wakes the screen once");
        drop = nullptr;
        tap(4, 1, false);
        run(1500);
        ck(A == "" && !live(1, 0), "tapped off by hand: goes", A);
        tap(4, 0, false);
        run(1000);
        tap(4, 1, true);
        run(1000);
        drop = lost;
        tap(4, 0, true);
        run(12000);
        ck(A != "", "again: listed", A);
        drop = nullptr;
        sy<void (*)(int, int, int, bool)>(4, "sc_plotter")(sy<int (*)()>(1, "su_addr")(), 2, 1, false);
        run(3000);
        ck(A == "" && !live(1, 0), "switched off from a chart plotter: goes", A);
        tap(4, 0, false);
        run(1000);
        tap(4, 1, true);
        run(1000);
        drop = lost;
        tap(4, 0, true);
        run(12000);
        string only = "{\"circuits\":[{\"name\":\"Nav\",\"unit\":1,\"ch\":1}]}";
        ck(A != "", "listed again", A);
        apply(4, only.c_str());
        run(1000);
        ck(A == "", "its circuit removed: goes", A);
        drop = nullptr;
        apply(4, L("", ",\"timer\":1").c_str());
        run(1500);
        tap(4, 0, false);
        run(1500);
        tap(4, 0, true);
        run(1000);
        drop = [](int k, const Fr &f) { return k == 0 && pgnOf(f.id) == 127502; };
        run(75000);
        ck(A == "!Timer didn't work: A1 still on", "timer's switch-off lost: alert", A);
        uint32_t t0 = T;
        drop = nullptr;
        while (live(0, 0) && T - t0 < 90000) run(10);
        run(1000);
        ck(!live(0, 0) && A == "", "it tries again a minute later, and the alert goes", to_string(T - t0) + " ms " + A);
        epoch0 = 1797897600u + 8 * 3600 + 20 * 60 - T / 1000;
        sy<void (*)(double, double)>(4, "sc_pos")(50.8, -1.3);
        apply(4, L("", ",\"suntimer\":true").c_str());
        run(1500);
        tap(4, 0, true);
        run(3000);
        drop = [](int k, const Fr &f) { return k == 0 && pgnOf(f.id) == 127502; };
        t0 = T;
        while (A == "" && T - t0 < 2400000) run(1000);
        ck(live(0, 0) && A == "!Sunrise switch-off didn't work: A1 still on", "sunrise switch-off lost: alert", A);
        w0 = D[4].wakes;
        run(150000);
        ck(D[4].wakes == w0, "two more tries: no more waking");
        D[4].on = false;
        start(4, false);
        drop = nullptr;
        run(15000);
        ck(!live(0, 0) && A == "", "screen restarted, network back: goes off", A);
        tap(4, 0, true);
        run(90000);
        ck(live(0, 0), "turned on by hand afterwards: stays on");
        j = "{\"circuits\":[{\"name\":\"Main\",\"unit\":1,\"ch\":1,\"with\":[\"1.2\",\"1.3\",\"1.4\",\"2.1\",\"2.2\",\"2.3\",\"2."
            "4\"]}";
        for (int k = 2; k <= 8; k++)
            j += ",{\"name\":\"C" + to_string(k) + "\",\"unit\":" + to_string(k < 5 ? 1 : 2) +
                 ",\"ch\":" + to_string(k < 5 ? k : k - 4) + "}";
        apply(4, (j + "]}").c_str());
        run(1500);
        tap(4, 0, false);
        run(4000);
        drop = lost;
        tap(4, 0, true);
        run(12000);
        ck(A.find("and 3 more") != string::npos, "four at once: one alert", A);
        drop = nullptr;
    }
    if (t == "unit") {
        start(0, true);
        uint32_t t0 = T;
        run(2000);
        ck(firstStatus && firstStatus - t0 < 700, "status sent as soon as the address is claimed",
           to_string(firstStatus - t0) + " ms");
        start(1, true);
        start(4, false);
        run(12000);
        apply(4, L("").c_str());
        run(2500);
        auto plot = [&](int ch, bool on) {
            acks.clear();
            sy<void (*)(int, int, int, bool)>(4, "sc_plotter")(sy<int (*)()>(0, "su_addr")(), 1, ch, on);
            run(200);
            if (acks.size() < 2) return -1;
            return acks[1].b[1] >> 4 & 15;
        };
        int e = plot(1, true);
        ck(e == 0 && live(0, 0), "chart plotter's command: done and acknowledged", to_string(e));
        D[0].i2c = false;
        e = plot(2, true);
        ck(e == 2 && !live(0, 1), "relay board not answering: says it couldn't", to_string(e));
        run(6000);
        e = plot(1, true);
        ck(e == 2, "nor claims that a relay it can't reach is already on", to_string(e));
        D[0].i2c = true;
        run(5000);
        e = plot(2, true);
        ck(e == 0 && live(0, 1), "answers again: done", to_string(e));
        logs.clear();
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        run(6000);
        ck(hasLog("WARNING: another device") >= 2, "two units with one ID: both notice",
           to_string(hasLog("WARNING: another device")));
        D[2].on = false;
        run(12000);
        ck(hasLog("No other device is switch unit 1 now") == 1, "one gone: the other says so");
    }
    if (t == "clash") {
        up();
        apply(4, L("").c_str());
        run(2500);
        tap(4, 5, true);
        run(1000);
        start(2, true);
        run(6000);
        ck(st(4, 0) == 5, "two units with one ID: clash shown", SN[st(4, 0)]);
        cmds.clear();
        for (int k = 0; k < 10; k++) {
            tap(4, k % 4, true);
            run(2000);
        }
        int on = 0;
        for (int c = 0; c < 8; c++) on += live(0, c) + live(2, c);
        ck(cmds.empty() && !on, "tapped 10 times: nothing sent, neither unit switches",
           to_string(cmds.size()) + " sent, " + to_string(on) + " on");
        tap(4, 5, false);
        run(1000);
        ck(!live(1, 1) && st(4, 5) == 0, "the other unit still switches", SN[st(4, 5)]);
        D[2].on = false;
        run(16000);
        ck(!live(0, 0) && !live(0, 1), "one gone: no earlier tap comes through");
        tap(4, 0, true);
        run(1000);
        ck(live(0, 0) && st(4, 0) == 1, "and it switches again", SN[st(4, 0)]);
    }
    if (t == "chtest") {
        up();
        string j = "{\"title\":\"K\",\"circuits\":[{\"name\":\"A\",\"unit\":1,\"ch\":1,\"off\":[\"2.1\"],\"with\":[\"1.2\"]},"
                   "{\"name\":\"C\",\"unit\":1,\"ch\":2},{\"name\":\"B\",\"unit\":2,\"ch\":1},"
                   "{\"name\":\"Ask\",\"unit\":2,\"ch\":2,\"confirm\":true}]}";
        apply(4, j.c_str());
        run(2500);
        tap(4, 2, true);
        run(2000);
        auto test = [&](int u, int c) { return sy<bool (*)(int, int)>(4, "sc_test")(u, c); };
        // Starts a test and times how long the output is live
        auto timed = [&] {
            uint32_t t0 = T;
            while (!live(0, 0) && T - t0 < 1000) run(1);
            t0 = T;
            while (live(0, 0) && T - t0 < 20000) run(1);
            return T - t0;
        };
        bool ok = test(1, 1);
        run(1500);
        ck(ok && live(0, 0), "channel test: comes on");
        ck(live(1, 0) && !live(0, 1), "without running its rules");
        ck(!test(1, 2), "a second test at once: refused");
        uint32_t ms = 1500 + timed();
        ck(!live(0, 0) && ms > 2800 && ms < 4000, "goes off after 3 seconds", to_string(ms) + " ms");
        run(12000);
        ck(live(1, 0) && !live(0, 1), "nor any rules when it goes off");
        int lost = 0;
        drop = [&](int k, const Fr &f) { return k == 0 && pgnOf(f.id) == 127502 && live(0, 0) && lost++ < 2; };
        ok = test(1, 1);
        ms = timed();
        drop = nullptr;
        ck(ok && !live(0, 0) && lost >= 2 && ms < 9000, "first two offs lost: still goes off", to_string(ms) + " ms");
        run(12000);
        ck(!test(2, 1) && live(1, 0), "already on: refused, and left on");
        ck(!test(2, 2) && !test(1, 20) && !test(7, 1), "refused: asks first, no such channel, no such unit");
        run(1000);
        ck(!live(1, 1), "and nothing switched");
        tap(4, 0, true);
        run(4000);
        ck(live(0, 0) && live(0, 1) && !live(1, 0), "its rules run again after a test");
    }
    if (t == "buzzer") {   // channel 9
        auto beeps = [&](uint32_t ms) { int b = D[0].beeps; run(ms); return D[0].beeps - b; };
        up();
        ck(!D[0].beeps, "quiet at start-up");
        static char js[9000];
        sy<void (*)(char *, int)>(4, "sc_json")(js, 9000);
        ck(strstr(js, "\"off\",\"off\",\"off\",\"off\",\"off\",\"off\",\"off\",\"off\",\"off\"]"), "setup page lists 9 channels");
        bool ok = sy<bool (*)(int, int)>(4, "sc_test")(1, 9);
        int n = beeps(8000);
        ck(ok && n >= 5 && n <= 8 && !D[0].buzz && !beeps(3000), "Test beeps for 3 seconds, then stops", to_string(n) + " beeps");
        run(5000);
        string j = "{\"title\":\"K\",\"circuits\":[{\"name\":\"Horn\",\"unit\":1,\"ch\":9},{\"name\":\"A\",\"unit\":1,\"ch\":1,\"with\":[\"1.9\"]}]}";
        apply(4, j.c_str());
        run(2500);
        tap(4, 0, true);
        run(3000);
        n = beeps(5000);
        ck(st(4, 0) == 1 && n >= 9 && n <= 11, "as a switch: on, two beeps a second", to_string(n) + " in 5 s");
        ck(!live(0, 0), "and no relay moves");
        tap(4, 0, false);
        run(1000);
        ck(st(4, 0) == 0 && !D[0].buzz && !beeps(3000), "off: silent");
        tap(4, 1, true);
        run(3000);
        ck(live(0, 0) && st(4, 0) == 1 && beeps(2000) > 2, "a rule can sound it");
        power(0, false);
        D[0].buzz = false;
        run(3000);
        power(0, true);
        run(5000);
        ck(live(0, 0) && !beeps(3000) && st(4, 0) == 0, "power cut: relay back on, buzzer off", SN[st(4, 0)]);
        auto plot = [&](int ch, bool on) { sy<void (*)(int, int, int, bool)>(4, "sc_plotter")(sy<int (*)()>(0, "su_addr")(), 1, ch, on); };
        plot(9, true);
        run(2000);
        ck(beeps(2000) > 2 && st(4, 0) == 1, "a chartplotter can switch it on");
        D[0].i2c = false;
        run(6000);
        ck(beeps(2000) > 2 && st(4, 0) == 1 && st(4, 1) == 2, "relay board dead: the buzzer still works", SN[st(4, 0)]);
        plot(9, false);
        run(1500);
        ck(!beeps(3000) && st(4, 0) == 0, "and off again");
        D[0].i2c = true;
        run(3000);
        acks.clear();
        plot(10, true);
        run(1500);
        ck(!beeps(2000) && !acks.empty(), "channel 10: refused");
    }
    if (t == "alarm") {   // the fault alarm: a unit's buzzer, or a relay (unit 1 channel 5, unless it says)
        auto set = [&](int d, int u, int c) { return sy<bool (*)(int, int)>(d, "sc_alarm")(u, c); };
        auto beeps = [&](int d, uint32_t ms) { int b = D[d].beeps; run(ms); return D[d].beeps - b; };
        auto json = [&] { static char js[9000]; sy<void (*)(char *, int)>(4, "sc_json")(js, 9000); return string(js); };
        auto reset = [&](int i) { sy<void (*)(int)>(4, "sc_reset")(i); };
        auto fuse = [&](int d, int c, bool ok) { D[d].fuse[c] = ok; };
        // Everything on and quiet, then blow a fuse: how long the relay is live
        auto good = [&](int i, int d, int c) { fuse(d, c, true); tap(4, i, false); run(2500); tap(4, i, true); run(2500); };
        auto siren = [&](int d, int c) { uint32_t t0 = T; while (!live(d, c) && T - t0 < 4000) run(10); if (!live(d, c)) return 0u; t0 = T; while (live(d, c) && T - t0 < 60000) run(10); return T - t0; };
        up();
        apply(4, L("").c_str());   // units 1 and 2, channels 1 to 4
        run(2500);
        ck(json().find("\"alarm\":{\"unit\":255,\"ch\":9}") != string::npos, "starts as the buzzer");
        good(0, 0, 0);
        fuse(0, 0, false);
        run(1500);
        int n = beeps(0, 20000);
        ck(n > 38 && n < 42 && !D[1].beeps, "fuse blows: that unit's buzzer beeps", to_string(n) + " in 20 s");
        run(7000);
        ck(beeps(0, 1000) > 0, "still going at 29 s");
        run(2500);
        ck(!beeps(0, 60000) && st(4, 0) == 2, "stops after 30 s, and doesn't start again. The fault still shows");
        good(0, 0, 0);
        fuse(0, 0, false);
        run(4000);
        n = beeps(0, 2000);
        reset(0);
        run(1000);
        ck(n > 2 && !beeps(0, 30000), "fault reset: stops at once");
        int b0 = D[0].beeps;
        tap(4, 0, true);
        run(5000);
        ck(st(4, 0) == 2 && D[0].beeps - b0 > 6, "switched on with the fuse already blown: sounds");
        tap(4, 0, false);
        run(1500);
        ck(!beeps(0, 3000), "switched off again: stops");
        sy<void (*)(int, int, int, bool)>(4, "sc_plotter")(sy<int (*)()>(0, "su_addr")(), 1, 1, true);
        run(1000);
        n = beeps(0, 40000);
        ck(n > 50 && n < 62 && !beeps(0, 5000), "the same from a chartplotter: 30 s, once", to_string(n));
        good(0, 0, 0);
        fuse(0, 0, false);
        run(3000);
        fuse(0, 0, true);
        run(1500);
        ck(!beeps(0, 5000), "power back: stops");
        good(0, 0, 0); good(1, 0, 1);
        fuse(0, 0, false);
        run(20000);
        fuse(0, 1, false);
        run(20000);
        ck(beeps(0, 2000) > 2, "a second circuit fails at 20 s: 30 s from then");
        run(12000);
        ck(!beeps(0, 5000), "then quiet");
        good(0, 0, 0); good(1, 0, 1);
        b0 = D[0].beeps;
        fuse(0, 0, false); fuse(0, 1, false);
        run(29000);
        ck(D[0].beeps - b0 > 50, "both at once, as when the supply goes: one alarm");
        run(5000);
        good(0, 0, 0); good(1, 0, 1);

        ck(!set(4, 1, 1), "a channel in use: refused");
        ck(!set(4, 7, 5) && !set(4, 1, 12), "no such unit or channel: refused");
        ck(set(4, 1, 5), "unit 1 channel 5 chosen");
        run(3000);
        size_t k = 0; int two = 0;
        string js = json();
        while ((k = js.find("\"alarm\":{\"unit\":1,\"ch\":5}", k)) != string::npos) k++, two++;
        ck(two == 2, "both units report it", to_string(two));
        ck(!apply(4, "{\"title\":\"K\",\"circuits\":[{\"name\":\"X\",\"unit\":1,\"ch\":5}]}"), "a layout using that channel: refused");
        ck(!live(0, 4), "quiet until needed");
        int b = D[0].beeps + D[1].beeps;
        fuse(0, 0, false);
        uint32_t ms = siren(0, 4);
        ck(ms > 29500 && ms < 30500, "fault on its own unit: siren for 30 s", to_string(ms) + " ms");
        good(0, 0, 0);
        good(4, 1, 0);
        fuse(1, 0, false);
        ms = siren(0, 4);
        ck(ms > 29500 && ms < 30500, "fault on unit 2: unit 1's siren for 30 s", to_string(ms) + " ms");
        run(60000);
        ck(!live(0, 4), "and not again");
        ck(D[0].beeps + D[1].beeps == b, "no buzzers");
        good(4, 1, 0);
        fuse(1, 0, false);
        run(4000);
        bool was = live(0, 4);
        reset(4);
        run(1500);
        ck(was && !live(0, 4), "reset on the screen: siren stops");
        good(4, 1, 0);
        D[4].on = false;
        fuse(1, 0, false);
        ms = siren(0, 4);
        ck(ms > 29500 && ms < 30500, "screen off: works the same", to_string(ms) + " ms");
        start(4, false);
        run(12000);
        good(4, 1, 0);
        fuse(1, 0, false);
        run(4000);
        was = live(0, 4);
        sy<void (*)(int, int, int, bool)>(4, "sc_plotter")(sy<int (*)()>(0, "su_addr")(), 1, 5, false);
        run(1000);
        ck(was && !live(0, 4) && (run(40000), !live(0, 4)), "switched off from a chartplotter: silenced for good");
        int lost = 0;
        good(4, 1, 0);
        drop = [&](int to, const Fr &f) { return to == 0 && pgnOf(f.id) == 61184 && lost++ < 2; };
        fuse(1, 0, false);
        run(7000);
        drop = nullptr;
        ck(live(0, 4) && lost >= 2, "first two reports lost: still sounds");
        // Power cut on the siren's unit while it's sounding
        run(3000);
        power(0, false);
        run(8000);
        power(0, true);
        run(15000);
        ck(!live(0, 4) && live(0, 0), "power cut while sounding: siren stays off, circuits come back");
        ck(!siren(0, 4), "an old fault doesn't set it off after a restart");
        good(4, 1, 0);
        fuse(1, 0, false);
        run(4000);
        was = live(0, 4);
        D[0].on = false;
        run(500);
        start(0, true);
        run(3000);
        ck(was && !live(0, 4), "processor restart while sounding: siren goes off");
        good(4, 1, 0);
        power(0, false);
        run(12000);
        fuse(1, 0, false);
        run(1500);
        ck(beeps(1, 5000) > 8, "siren's unit is off: unit 2 uses its own buzzer");
        power(0, true);
        run(40000);
        good(4, 1, 0);
        D[0].fuse[4] = false;   // the siren's own fuse
        b = D[0].beeps;
        fuse(1, 0, false);
        run(35000);
        ck(D[0].beeps == b, "a fault on the siren's own channel doesn't set it off");
        D[0].fuse[4] = true;
        // Sensing off: nothing to go on
        good(4, 1, 0);
        sy<bool (*)(int, int)>(4, "sc_sense")(2, 0xFE);
        run(3000);
        fuse(1, 0, false);
        ck(!siren(0, 4), "a channel with sensing off can't set it off");
        sy<bool (*)(int, int)>(4, "sc_sense")(2, 0xFF);
        run(3000);
        good(4, 1, 0);
        ck(set(4, 2, 6), "moved to unit 2 channel 6");
        run(3000);
        fuse(1, 0, false);
        run(2500);
        ck(live(1, 5) && !live(0, 4), "only the new one sounds");
        ck(set(4, 0, 9), "back to the buzzers while it's sounding");
        run(1500);
        ck(!live(1, 5), "siren goes off");
        run(40000);
        good(4, 1, 0);
        int b1 = D[1].beeps; b = D[0].beeps;
        fuse(1, 0, false);
        run(5000);
        ck(D[1].beeps - b1 > 6 && D[0].beeps == b && !live(1, 5), "and unit 2's own buzzer does it");
    }
    if (t == "share") {   // the screens keep the fault alarm choice, and every unit is given it
        auto set = [&](int u, int c) { return sy<bool (*)(int, int)>(4, "sc_alarm")(u, c); };
        auto json = [&] { static char js[9000]; sy<void (*)(char *, int)>(4, "sc_json")(js, 9000); return string(js); };
        auto n = [&](int u, int c) {   // how many units say this is the alarm
            string js = json(), w = "\"alarm\":{\"unit\":" + to_string(u) + ",\"ch\":" + to_string(c) + "}";
            int k = 0;
            for (size_t i = 0; (i = js.find(w, i)) != string::npos; i++) k++;
            return k;
        };
        auto good = [&](int i, int d, int c) { D[d].fuse[c] = true; tap(4, i, false); run(2500); tap(4, i, true); run(2500); };
        start(0, true);   // one unit, ID 1
        start(4, false);
        run(12000);
        apply(4, "{\"title\":\"K\",\"circuits\":[{\"name\":\"Old\",\"unit\":1,\"ch\":1}]}");
        run(2500);
        ck(set(1, 3), "one unit: channel 3 chosen");
        run(2000);
        start(1, true);   // a new one, ID 2, with nothing set up
        run(8000);
        ck(n(1, 3) == 2, "a new unit takes it, before anything is set up", to_string(n(1, 3)) + " of 2");
        apply(4, "{\"title\":\"K\",\"circuits\":[{\"name\":\"New\",\"unit\":2,\"ch\":1}]}");
        run(2500);
        good(0, 1, 0);
        int b = D[1].beeps;
        D[1].fuse[0] = false;
        run(5000);
        ck(live(0, 2) && D[1].beeps == b, "fault on the new unit: unit 1's siren sounds, and no buzzer");
        good(0, 1, 0);
        ck(!live(0, 2), "power back: quiet");

        D[1].on = false;
        run(3000);
        ck(set(0, 9), "back to the buzzers with unit 2 off");
        run(2000);
        start(1, true);
        run(8000);
        ck(n(255, 9) == 2, "it takes the change when it comes back", to_string(n(255, 9)) + " of 2");
        good(0, 1, 0);
        b = D[1].beeps;
        D[1].fuse[0] = false;
        run(5000);
        ck(D[1].beeps - b > 6 && !live(0, 2), "and beeps for its own fault");
        good(0, 1, 0);

        // The other way round: the older unit's choice doesn't come back with it
        ck(set(1, 5), "unit 1 channel 5");
        run(2000);
        D[0].on = false;
        run(3000);
        ck(set(2, 6), "moved to unit 2 with unit 1 off");
        run(2000);
        start(0, true);
        run(8000);
        ck(n(2, 6) == 2, "unit 1 gives way", to_string(n(2, 6)) + " of 2");

        // Everything off and on, and no screen
        D[4].on = false;
        power(0, false);
        power(1, false);
        run(3000);
        power(1, true);
        run(500);
        power(0, true);
        run(8000);
        start(4, false);
        run(25000);
        ck(n(2, 6) == 2, "kept through a power cut", to_string(n(2, 6)) + " of 2");

        // The siren's unit fails, and a blank one with its ID goes in
        D[1].on = false;
        run(20000);
        power(1, false);
        D[1].store.clear();
        run(1000);
        power(1, true);
        run(12000);
        ck(n(2, 6) == 2, "a blank replacement for the siren's unit: takes it", to_string(n(2, 6)) + " of 2");
        D[0].fuse[0] = false;
        sy<void (*)(int, int, int, bool)>(4, "sc_plotter")(sy<int (*)()>(0, "su_addr")(), 1, 1, true);
        run(4000);
        ck(live(1, 5), "and sounds for the other unit's faults");
        sy<void (*)(int, int, int, bool)>(4, "sc_plotter")(sy<int (*)()>(0, "su_addr")(), 1, 1, false);
        D[0].fuse[0] = true;
        run(3000);

        // Check for faults is kept by the screen too
        auto sense = [&](int d) { return (int)(uint8_t)D[d].store["p:n2k:sense"][0]; };
        ck(sy<bool (*)(int, int)>(4, "sc_sense")(2, 0xF7), "channel 4 of unit 2 not checked");
        run(2000);
        D[1].on = false;
        run(1000);
        D[1].store.clear();
        start(1, true);
        run(12000);
        ck(D[1].store.count("p:n2k:sense") && sense(1) == 0xF7, "a blank replacement: channel 4 still isn't checked");
        ck(json().find("\"sense\":247") != string::npos, "and the setup page shows it");
        D[4].on = false;
        run(500);
        D[4].store.clear();
        start(4, false);
        run(40000);
        ck(sense(1) == 0xF7 && json().find("\"sense\":247") != string::npos && n(2, 6) == 2, "a blank screen: takes both settings from the units");
        apply(4, "{\"title\":\"K\",\"circuits\":[{\"name\":\"New\",\"unit\":2,\"ch\":1}]}");
        start(5, false);
        run(25000);
        ck(sy<bool (*)(int, int)>(5, "sc_sense")(2, 0xFB), "changed on a second screen");
        run(30000);
        ck(sense(1) == 0xFB, "and it stays changed");
        D[5].on = false;
        D[5].store.clear();
        run(500);

        // Messages lost when it joins
        int lost = 0;
        drop = [&](int, const Fr &f) { return pgnOf(f.id) == 61184 && lost++ < 6; };
        D[0].store.clear();
        D[0].on = false;
        run(500);
        start(0, true);
        run(25000);
        drop = nullptr;
        ck(lost >= 6 && n(2, 6) == 2, "first messages lost: still takes it", to_string(n(2, 6)) + " of 2");

        // A new unit with the jumpers not set yet has the same ID as unit 1
        ck(set(1, 5), "unit 1 channel 5 again");
        run(2000);
        D[2].store.clear();
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        run(15000);
        ck(n(1, 5) == 2, "a third unit with unit 1's ID changes nothing", to_string(n(1, 5)));
        D[2].on = false;
        run(12000);
        D[2].store["p:n2k:id"] = string(1, (char)3);
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        run(12000);
        ck(n(1, 5) == 3, "given its own ID: takes the alarm", to_string(n(1, 5)) + " of 3");

        // Unit 3 goes home, is set to its own channel 8, and comes back
        auto bench = [&] { D[2].store["p:n2k:alarm"] = string("\x08\x03", 2); };
        D[2].on = false;
        run(12000);
        bench();
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        run(12000);
        ck(n(1, 5) == 3, "a unit set up differently on the bench: takes the boat's", to_string(n(1, 5)) + " of 3");
        ck(!live(2, 7), "its old alarm channel is quiet");
        // The same, with everything switched on together
        for (int d : {0, 1, 2, 4}) D[d].on = false;
        run(3000);
        bench();
        start(4, false);
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        run(3000);
        start(0, true);
        start(1, true);
        run(30000);
        ck(n(1, 5) == 3, "and when it's all switched on together", to_string(n(1, 5)) + " of 3");
        // Only the bench unit on at first
        for (int d : {0, 1, 2, 4}) D[d].on = false;
        run(3000);
        bench();
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        start(4, false);
        run(60000);
        start(0, true);
        start(1, true);
        run(15000);
        ck(n(1, 5) == 3, "and when the others come on a minute later", to_string(n(1, 5)) + " of 3");

        // Two screens
        auto on2 = [&](int u, int c) { return sy<bool (*)(int, int)>(5, "sc_alarm")(u, c); };
        start(5, false);
        run(25000);
        apply(5, "{\"title\":\"K\",\"circuits\":[{\"name\":\"New\",\"unit\":2,\"ch\":1}]}");
        ck(on2(2, 7), "changed on a second screen");
        run(20000);
        ck(n(2, 7) == 3, "both screens agree, and the units", to_string(n(2, 7)) + " of 3");
        D[5].on = false;
        run(1000);
        ck(set(1, 5), "changed while the second is off");
        run(3000);
        start(5, false);
        run(40000);
        ck(n(1, 5) == 3, "it takes the newer one", to_string(n(1, 5)) + " of 3");
        D[4].on = false;
        run(1000);
        ck(on2(1, 6), "changed on the second with the first off");
        run(2000);
        start(4, false);
        run(40000);
        ck(n(1, 6) == 3, "and the first takes that", to_string(n(1, 6)) + " of 3");
        D[5].store.clear();
        D[5].on = false;
        run(500);
        start(5, false);
        run(40000);
        ck(n(1, 6) == 3, "a new second screen changes nothing", to_string(n(1, 6)) + " of 3");
        D[4].on = false;
        D[5].on = false;
        D[4].store.clear();
        run(500);
        start(4, false);
        run(40000);
        apply(4, "{\"title\":\"K\",\"circuits\":[{\"name\":\"New\",\"unit\":2,\"ch\":1}]}");
        ck(n(1, 6) == 3, "a new screen alone takes what the units have", to_string(n(1, 6)) + " of 3");
        loss = 0.2;
        ck(set(2, 7), "changed on it");
        run(60000);
        loss = 0;
        run(8000);
        ck(n(2, 7) == 3, "1 in 5 messages lost: all told in the end", to_string(n(2, 7)) + " of 3");
        int sent = 0;
        drop = [&](int k, const Fr &f) { sent += k == 0 && pgnOf(f.id) == 61184; return false; };
        run(60000);
        drop = nullptr;
        ck(sent <= 28, "then only 4 short reminders every 10 s", to_string(sent) + " a minute");
    }
    if (t == "sense") {
        auto sense = [&](int u, int m) { return sy<bool (*)(int, int)>(4, "sc_sense")(u, m); };
        up();
        apply(4, L("").c_str());
        run(2500);
        D[0].fuse[0] = D[0].fuse[1] = D[1].fuse[0] = false;
        for (int i : {0, 1, 4}) tap(4, i, true);
        run(3000);
        ck(st(4, 0) == 2 && st(4, 1) == 2 && st(4, 4) == 2, "three blown fuses: three faults");
        ck(sense(1, 0xFE), "sensing off for one channel: sent");
        run(3000);
        ck(st(4, 0) == 1, "that one shows what its relay does", SN[st(4, 0)]);
        ck(st(4, 1) == 2 && st(4, 4) == 2, "other channel and other unit still sensed");
        power(0, false);
        run(1000);
        power(0, true);
        run(4000);
        ck(st(4, 0) == 1 && st(4, 1) == 2, "kept after a power cut", SN[st(4, 0)]);
        sense(1, 0xFF);
        run(3000);
        ck(st(4, 0) == 2, "sensing back on: fault again", SN[st(4, 0)]);
        ck(!sense(7, 0) && !sense(1, 256), "refused: no such unit, bad value");
    }
    if (t == "supply") {
        char b[300];
        auto why = [&](int i) {
            sy<void (*)(int, char *, int)>(4, "sc_detail")(i, b, 300);
            return string(b);
        };
        up();
        apply(4, L("").c_str());
        run(2500);
        for (int i : {0, 1, 2, 5}) tap(4, i, true);
        run(3000);
        for (int c = 0; c < 8; c++) D[0].fuse[c] = false;
        run(3000);
        int right = 0;
        for (int i = 0; i < 3; i++) right += st(4, i) == 2 && why(i).find("Several circuits lost power") != string::npos;
        ck(right == 3, "supply to the fuses lost: all three say so", why(0));
        ck(st(4, 3) == 0 && st(4, 5) == 1, "a circuit that's off, and the other unit: not affected");
        for (int c = 0; c < 8; c++) D[0].fuse[c] = true;
        run(3000);
        ck(st(4, 0) == 1 && st(4, 1) == 1 && st(4, 2) == 1, "supply back: all on");
        D[0].fuse[0] = false;
        run(3000);
        ck(st(4, 0) == 2 && why(0).find("Lost power") != string::npos, "one goes: its own fuse, not the supply", why(0));
        run(2000);
        D[0].fuse[1] = false;
        run(3000);
        ck(st(4, 1) == 2 && why(1).find("Lost power") != string::npos && why(0).find("Lost power") != string::npos,
           "another goes later: its own fuse too", why(1));
        tap(4, 3, true);
        run(1000);
        tap(4, 3, false);
        run(1000);
        D[0].fuse[3] = false;
        tap(4, 3, true);
        run(3000);
        ck(st(4, 3) == 2 && why(3).find("No power when switched on") != string::npos, "never came on: no output", why(3));
    }
    if (t == "wrap") {
        T = 0xFFFFFFFFu - 20000;
        up();
        apply(4, L("", ",\"timer\":1").c_str());
        int w = 0;
        errs = 0;
        for (int k = 0; k < 100; k++) {
            bool on = k % 2;
            tap(4, 0, on);
            run(300);
            w += live(0, 0) != on;
        }
        ck(!w && !errs, "50-day clock wrap: switching fine", to_string(w) + " " + to_string(errs));
    }
    if (t == "fixes") {
        up();
        apply(4, L("").c_str());
        run(2500);
        tap(4, 0, true);
        tap(4, 5, true);
        run(3000);
        int seen = 0;
        for (int k = 0; k < 20; k++) {
            D[0].i2c = false;
            run(700 + rand() % 900);
            D[0].i2c = true;
            run(1500);
            if (st(4, 0) != 1) seen++;
        }
        ck(!seen, "relay board misses one or two answers: nothing shown", to_string(seen));
        D[0].i2c = false;
        D[0].tca[1] = 0xFF;
        D[0].tca[3] = 0xFF;
        run(7000);
        char b[300];
        sy<void (*)(int, char *, int)>(4, "sc_detail")(0, b, 300);
        ck(st(4, 0) == 2 && strstr(b, "Relay board"), "relay board stops answering while running: fault and reason",
           string(SN[st(4, 0)]) + " " + b);
        ck(st(4, 5) == 1 && live(1, 1), "other unit unaffected");
        D[0].i2c = true;
        run(5000);
        ck(live(0, 0) && st(4, 0) == 1 && !live(0, 1), "answers again: relays set as before", SN[st(4, 0)]);
        D[0].fuse[0] = false;
        run(2000);
        D[0].i2c = false;
        run(6000);
        D[0].i2c = true;
        run(5000);
        sy<void (*)(int, char *, int)>(4, "sc_detail")(0, b, 300);
        ck(st(4, 0) == 2 && !strstr(b, "Relay board"), "a blown fuse is still a fault afterwards", b);
        D[0].fuse[0] = true;
        run(3000);
        int off = 0;
        for (int k = 1; k <= 40; k++) {
            D[0].on = false;
            run(50);
            D[0].store.erase("p:n2k:relays");
            skipI2c = k;
            start(0, true);
            skipI2c = min(skipI2c, 3);
            for (int q = 0; q < 2500; q++) {
                run(1);
                if (!live(0, 0)) {
                    off++;
                    break;
                }
            }
            if (!live(0, 0)) {
                skipI2c = 0;
                tap(4, 0, true);
                run(2000);
            }
        }
        ck(!off, "restart with failed reads: relays held", to_string(off) + " of 40 dropped");
        skipI2c = 0;
        for (int i = 0; i < 4; i++) tap(4, i, true);
        run(2000);
        D[0].on = false;
        D[0].tca[1] = 0xFF;
        for (int c = 0; c < 8; c++) D[0].fuse[c] = true;
        D[0].store.erase("p:n2k:relays");
        start(0, true);
        run(4000);
        power(0, false);
        run(1000);
        power(0, true);
        run(4000);
        int on = 0;
        for (int c = 0; c < 8; c++) on += live(0, c);
        ck(on == 8, "all 8 on after a full reflash: restored at the next power-up", to_string(on) + " of 8");
        tap(4, 0, false);
        run(2000);
        start(2, true);
        *(int *)dlsym(D[2].h, "DEV") = 2;
        run(6000);
        ck(st(4, 0) == 5, "two units with one ID: clash shown");
        D[2].on = false;
        run(16000);
        ck(st(4, 0) != 5, "clash clears");
        T += 2160000000u;
        run(16000);
        ck(st(4, 0) != 5, "25 days later: still clear", SN[st(4, 0)]);
        tap(4, 0, true);
        run(2000);
        ck(live(0, 0), "and it still switches");
    }
    printf("%s: %d passed, %d failed\n", t.c_str(), pass, failn);
}
