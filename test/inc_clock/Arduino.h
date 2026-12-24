#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string>
uint32_t millis();
uint32_t micros();
class String : public std::string {
  public:
    String() {}
    String(const char *s) : std::string(s ? s : "") {}
    String(const std::string &s) : std::string(s) {}
    unsigned int length() const { return size(); }
};
struct Print {
    virtual size_t write(uint8_t) = 0;
    virtual size_t write(const uint8_t *, size_t) = 0;
    void printf(const char *, ...) {}
    void println(const char * = "") {}
    void print(const char *) {}
};
struct HWSerial : Print {
    size_t write(uint8_t) override { return 1; }
    size_t write(const uint8_t *, size_t n) override { return n; }
};
extern HWSerial Serial;
#define PROGMEM
#include <algorithm>
using std::max;
using std::min;
