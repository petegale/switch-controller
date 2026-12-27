// The battery monitor's Bluetooth: on only while there's a key and setup is closed
#include "bmv.cpp"
#include <cstdio>

static int bad = 0;
static void check(const char *what, bool ok) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) bad++;
}
static bool on() { return bleOn && bleScanning; }
static bool off() { return !bleOn && !bleScanning; }

int main() {
    const char *KEY = "00112233445566778899aabbccddeeff";
    bmv_begin("");
    check("no key: Bluetooth stays off", off() && !bmv_configured());
    bmv_pause(true);
    check("a bad key is refused", !bmv_set_key("123") && !bmv_configured() && off());
    check("a key saved in setup is kept, but Bluetooth stays off", bmv_set_key(KEY) && bmv_configured() && off());
    bmv_pause(false);
    check("closing setup starts listening", on());
    bleScan.cb->onScanEnd({}, 0);
    check("it keeps listening when a scan ends", on());
    bmv_pause(true);
    check("opening setup turns Bluetooth off", off() && bmv_configured());
    bmv_pause(true);
    check("opening it twice does no harm", off());
    bmv_set_key("");
    bmv_pause(false);
    check("key removed: stays off after setup", off() && !bmv_configured());
    bleFails = true;
    bmv_set_key(KEY);
    check("Bluetooth fails to start: the key is kept", off() && bmv_configured());
    bleFails = false;
    bmv_pause(true);
    bmv_pause(false);
    check("and it tries again after setup", on());
    return bad != 0;
}
