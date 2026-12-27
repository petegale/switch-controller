// The battery monitor's Bluetooth: listens when there's a key, and only if there's memory for it
#include "bmv.cpp"
#include <cstdio>

static int bad = 0;
static void check(const char *what, bool ok) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) bad++;
}

int main() {
    const char *KEY = "00112233445566778899aabbccddeeff";
    bmv_begin("");
    check("no key: Bluetooth stays off", !bleOn && !bmv_configured());
    check("a bad key is refused", !bmv_set_key("123") && !bmv_configured() && !bleOn);
    freeMemory = 47848;   // measured on a 4.3" screen that crashed here
    check("too little memory: the key is kept, Bluetooth isn't started", bmv_set_key(KEY) && bmv_configured() && !bleOn);
    freeMemory = 100000;
    bleFails = true;
    bmv_set_key(KEY);
    check("Bluetooth fails to start: nothing listens", bmv_configured() && !bleScanning);
    bleFails = false;
    bmv_set_key(KEY);
    check("enough memory: listening", bleOn && bleScanning);
    bleScan.cb->onScanEnd({}, 0);
    check("it keeps listening when a scan ends", bleScanning);
    freeMemory = 40000;   // Bluetooth has taken its share
    bmv_set_key("");
    check("key removed: stops listening", !bleScanning && !bmv_configured());
    check("and starts again with a new one", bmv_set_key(KEY) && bleScanning);
    return bad != 0;
}
