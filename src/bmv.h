#pragma once
#include <stdint.h>
#include <stddef.h>

// Battery voltage and current from a Victron BMV-712 (or another Victron battery
// monitor), read from its Bluetooth "Instant Readout" broadcasts. Nothing connects
// or pairs: the screen only listens. The broadcasts are encrypted with the key shown
// in VictronConnect (Product info, Instant Readout via Bluetooth, Show).

// Start listening, if a key has been saved. key_hex: 32 hex digits, or "" for none.
void bmv_begin(const char *key_hex);

// Change the key ("" turns it off). Returns false if it isn't 32 hex digits.
bool bmv_set_key(const char *key_hex);

// Turns Bluetooth off while setup is open, so the setup Wi-Fi has the radio and memory to itself
void bmv_pause(bool on);

bool bmv_configured();

// Everything in one broadcast. NAN / -1 where the BMV says "not available".
struct BmvData {
    float volts, amps;        // amps + = charging
    float soc;                // state of charge, %
    float consumed_ah;        // since last full, negative
    int32_t ttg_min;          // time to go, minutes; -1 = not available (e.g. charging)
    uint8_t aux_type;         // 0 starter voltage, 1 midpoint voltage, 2 temperature, 3 none
    float aux;                // volts, or degrees C for temperature
    uint16_t alarm;           // BMV_ALARM_* bits
};
enum {
    BMV_ALARM_LOW_V = 1, BMV_ALARM_HIGH_V = 2, BMV_ALARM_LOW_SOC = 4, BMV_ALARM_LOW_START_V = 8,
    BMV_ALARM_HIGH_START_V = 16, BMV_ALARM_LOW_TEMP = 32, BMV_ALARM_HIGH_TEMP = 64, BMV_ALARM_MID_V = 128,
};
const char *bmv_alarm_name(uint16_t alarm);   // the first one set, e.g. "low voltage"; "" for none

// The latest reading, if one arrived in the last BMV_STALE_MS.
bool bmv_reading(float &volts, float &amps, uint32_t &age_ms);
bool bmv_data(BmvData &d, uint32_t &age_ms);
static const uint32_t BMV_STALE_MS = 30000;

// Test data in place of the BMV (nothing is broadcast; not saved)
void bmv_inject(const BmvData &d);
