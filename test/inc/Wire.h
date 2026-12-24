#pragma once
#include <Arduino.h>
struct TW {
    uint8_t reg = 0, n = 0;
    void begin(int, int, int) {}
    void beginTransmission(uint8_t) { n = 0; }
    void write(uint8_t v) {
        if (!n++)
            reg = v;
        else
            pend = v;
    }
    uint8_t pend = 0;
    int endTransmission(bool = true) {
        if (!host_i2c_ok(DEV)) return 2;
        if (n > 1) host_tca(DEV)[reg] = pend;
        return 0;
    }
    int requestFrom(uint8_t, uint8_t) { return host_i2c_ok(DEV) ? 1 : 0; }
    uint8_t read() { return host_tca(DEV)[reg]; }
};
extern TW Wire;
