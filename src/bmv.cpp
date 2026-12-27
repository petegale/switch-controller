#include "bmv.h"
#include "net.h"
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <mbedtls/aes.h>

// Victron Instant Readout: manufacturer data with company ID 0x02E1. After the ID:
//   0-1  prefix, 2-3 model, 4 readout type (2 = battery monitor), 5-6 IV (little-endian),
//   7    first byte of the key (a quick check that it's ours), 8.. encrypted record.
// AES-128-CTR, counter block = the IV as a 128-bit little-endian number.
// Battery monitor record, bit-packed, least significant bit first:
//   16 time to go (min), 16 voltage (signed, 0.01 V), 16 alarm, 16 aux,
//   2 aux type, 22 current (signed, 0.001 A), 20 consumed Ah, 10 state of charge.

static const uint16_t VICTRON_ID = 0x02E1;
static const uint8_t TYPE_BATTERY_MONITOR = 0x02;

static volatile bool running = false;   // Bluetooth is on
static bool paused = false;             // setup is open

// Set by the main loop, used by the Bluetooth task: change or copy these only inside the lock
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t key[16];
static volatile bool haveKey = false;
static uint32_t keyNumber = 0;   // goes up with each change of key
static BmvData last;
static uint32_t lastAt = 0;   // millis() of the last good reading, 0 = none

static bool parse_key(const char *hex, uint8_t out[16]) {
    if (!hex || strlen(hex) != 32) return false;
    for (int i = 0; i < 16; i++) {
        char b[3] = { hex[2 * i], hex[2 * i + 1], 0 };
        if (!isxdigit((unsigned char)b[0]) || !isxdigit((unsigned char)b[1])) return false;
        out[i] = (uint8_t)strtoul(b, nullptr, 16);
    }
    return true;
}

static uint32_t bits(const uint8_t *d, int &pos, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++, pos++) {
        if (d[pos / 8] & (1 << (pos % 8))) v |= 1u << i;
    }
    return v;
}

static int32_t sbits(const uint8_t *d, int &pos, int n) {
    uint32_t v = bits(d, pos, n);
    if (v & (1u << (n - 1))) v |= ~((1u << n) - 1);   // sign-extend
    return (int32_t)v;
}

static void handle(const uint8_t *m, size_t len) {
    // m starts with the company ID
    if (len < 2 + 8 + 15 || (m[0] | (m[1] << 8)) != VICTRON_ID) return;
    const uint8_t *d = m + 2;
    size_t dl = len - 2;
    uint8_t k[16];
    portENTER_CRITICAL(&lock);
    bool have = haveKey;
    uint32_t number = keyNumber;
    memcpy(k, key, 16);
    portEXIT_CRITICAL(&lock);
    if (!have || d[4] != TYPE_BATTERY_MONITOR || d[7] != k[0]) return;

    uint8_t counter[16] = { d[5], d[6] }, stream[16], plain[16] = {};
    size_t off = 0, n = dl - 8 > 16 ? 16 : dl - 8;
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, k, 128);
    mbedtls_aes_crypt_ctr(&aes, n, &off, counter, stream, d + 8, plain);
    mbedtls_aes_free(&aes);

    int pos = 0;
    uint32_t ttg = bits(plain, pos, 16);
    int32_t centivolts = sbits(plain, pos, 16);
    uint32_t alarm = bits(plain, pos, 16);
    uint32_t aux = bits(plain, pos, 16);
    uint32_t auxType = bits(plain, pos, 2);
    int32_t milliamps = sbits(plain, pos, 22);
    uint32_t consumed = bits(plain, pos, 20);
    uint32_t soc = bits(plain, pos, 10);
    if (centivolts == 0x7FFF || milliamps == 0x1FFFFF) return;   // not available
    // A wrong key decodes to nonsense: check it's plausible
    if (centivolts < 0 || centivolts > 7000 || (soc > 1000 && soc != 0x3FF)) return;

    BmvData r;
    r.volts = centivolts / 100.0f;
    r.amps = milliamps / 1000.0f;
    r.soc = soc == 0x3FF ? NAN : soc / 10.0f;
    r.consumed_ah = consumed == 0xFFFFF ? NAN : -(consumed / 10.0f);
    r.ttg_min = ttg == 0xFFFF ? -1 : (int32_t)ttg;
    r.aux_type = auxType;
    if (auxType == 2) r.aux = aux == 0xFFFF ? NAN : aux / 100.0f - 273.15f;   // kelvin
    else if (auxType == 3) r.aux = NAN;
    else r.aux = (int16_t)aux == 0x7FFF ? NAN : (int16_t)aux / 100.0f;
    r.alarm = alarm;

    portENTER_CRITICAL(&lock);
    if (number == keyNumber) {   // not if the key changed meanwhile: it may not be ours now
        last = r;
        lastAt = millis() ? millis() : 1;   // 0 means none; never stamp it in the future
    }
    portEXIT_CRITICAL(&lock);
}

// k: the new key, or nullptr for none. Forgets the last reading.
static void change_key(const uint8_t *k) {
    portENTER_CRITICAL(&lock);
    if (k) memcpy(key, k, 16);
    haveKey = k != nullptr;
    keyNumber++;
    lastAt = 0;
    portEXIT_CRITICAL(&lock);
}

class ScanCallbacks : public NimBLEScanCallbacks {
    void onResult(const NimBLEAdvertisedDevice *dev) override {
        if (!haveKey || !dev->haveManufacturerData()) return;
        std::string m = dev->getManufacturerData();
        handle((const uint8_t *)m.data(), m.size());
    }
    void onScanEnd(const NimBLEScanResults &, int) override {
        if (running) NimBLEDevice::getScan()->start(0, false, true);   // keep listening
    }
};
static ScanCallbacks callbacks;

// Bluetooth and Wi-Fi share one radio and the same short memory, so Bluetooth is shut down
// completely while setup is open. This is the only place that starts or stops it.
static void update() {
    bool want = haveKey && !paused;
    if (want == running) return;
    if (!want) {
        running = false;   // first, so the end of the scan doesn't start another
        NimBLEDevice::getScan()->stop();
        if (!NimBLEDevice::deinit(true)) Log.println("Battery monitor: Bluetooth didn't stop");
        else Log.println("Battery monitor: Bluetooth off");
        return;
    }
    if (!NimBLEDevice::init("")) {
        Log.println("Battery monitor: Bluetooth didn't start");
        return;
    }
    running = true;
    NimBLEScan *scan = NimBLEDevice::getScan();
    scan->setScanCallbacks(&callbacks, true);   // every broadcast, not just the first per device
    scan->setActiveScan(false);                 // listen only
    scan->setInterval(200);                     // ms; a short window leaves the radio free for Wi-Fi
    scan->setWindow(60);
    scan->setMaxResults(0);                     // keep nothing in memory
    if (scan->start(0, false, true)) Log.println("Battery monitor: listening for the BMV over Bluetooth");
    else Log.println("Battery monitor: couldn't start listening");
}

void bmv_begin(const char *key_hex) { if (key_hex && *key_hex) bmv_set_key(key_hex); }

bool bmv_set_key(const char *key_hex) {
    uint8_t k[16];
    bool any = key_hex && *key_hex;
    if (any && !parse_key(key_hex, k)) return false;
    change_key(any ? k : nullptr);
    update();
    return true;
}

void bmv_pause(bool on) {
    paused = on;
    update();
}

bool bmv_configured() { return haveKey; }

static bool injected = false;

bool bmv_data(BmvData &d, uint32_t &age_ms) {
    portENTER_CRITICAL(&lock);
    uint32_t at = lastAt;
    d = last;
    portEXIT_CRITICAL(&lock);
    if ((!haveKey && !injected) || !at) return false;
    age_ms = millis() - at;
    return age_ms < BMV_STALE_MS;
}

bool bmv_reading(float &volts, float &amps, uint32_t &age_ms) {
    BmvData d;
    if (!bmv_data(d, age_ms)) return false;
    volts = d.volts;
    amps = d.amps;
    return true;
}

void bmv_inject(const BmvData &d) {
    portENTER_CRITICAL(&lock);
    last = d;
    lastAt = millis() ? millis() : 1;   // 0 means none; never stamp it in the future
    injected = true;
    portEXIT_CRITICAL(&lock);
}

const char *bmv_alarm_name(uint16_t a) {
    if (a & BMV_ALARM_LOW_V)        return "low voltage";
    if (a & BMV_ALARM_HIGH_V)       return "high voltage";
    if (a & BMV_ALARM_LOW_SOC)      return "low state of charge";
    if (a & BMV_ALARM_LOW_START_V)  return "low starter voltage";
    if (a & BMV_ALARM_HIGH_START_V) return "high starter voltage";
    if (a & BMV_ALARM_LOW_TEMP)     return "low temperature";
    if (a & BMV_ALARM_HIGH_TEMP)    return "high temperature";
    if (a & BMV_ALARM_MID_V)        return "midpoint deviation";
    return a ? "alarm" : "";
}
