#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>
#include <ctype.h>
#include <time.h>
#include <string>
#include <algorithm>
#include "host.h"
extern "C" uint32_t millis();
extern "C" void delay(uint32_t);
class String : public std::string {
  public:
    String() {}
    String(const char *s) : std::string(s ? s : "") {}
    String(const std::string &s) : std::string(s) {}
    unsigned length() const { return size(); }
    size_t write(uint8_t c) {
        push_back((char)c);
        return 1;
    }
    size_t write(const uint8_t *b, size_t n) {
        append((const char *)b, n);
        return n;
    }
    void trim() {}
    void toLowerCase() {}
    void replace(const char *, const char *) {}
};
struct Print {
    virtual size_t write(uint8_t) = 0;
    virtual size_t write(const uint8_t *b, size_t) = 0;
    void printf(const char *f, ...) {
        char s[400];
        va_list a;
        va_start(a, f);
        vsnprintf(s, 400, f, a);
        va_end(a);
        host_log(DEV, s);
    }
    void println(const char *s = "") { host_log(DEV, s); }
    void print(const char *s) { host_log(DEV, s); }
};
struct HWSerial : Print {
    size_t write(uint8_t) override { return 1; }
    size_t write(const uint8_t *, size_t n) override { return n; }
    void begin(int) {}
    int available() { return 0; }
    int read() { return -1; }
};
extern HWSerial Serial;
struct ESPc {
    uint64_t getEfuseMac() { return 0x1000 + DEV * 77; }
    void restart() {}
};
extern ESPc ESP;
inline void setCpuFrequencyMhz(int) {}
inline void enableLoopWDT() {}
inline bool ledcAttach(int, int, int) { return true; }
inline bool ledcWrite(int, int duty) {
    host_buzz(DEV, duty > 0);
    return true;
}
inline void rgbLedWrite(int, int, int, int) {}
enum { INPUT, OUTPUT, INPUT_PULLUP, LOW = 0, HIGH = 1 };
void pinMode(int, int);
int digitalRead(int);
inline void digitalWrite(int, int) {}
#define PROGMEM
using std::max;
using std::min;
