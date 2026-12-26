#pragma once
#include <Arduino.h>
struct Preferences {
    std::string ns;
    Store &s() { return *(Store *)host_store(DEV); }
    std::string k(const char *n) { return "p:" + ns + ":" + n; }
    bool begin(const char *n, bool) {
        ns = n;
        return true;
    }
    void end() {}
    bool isKey(const char *n) { return s().count(k(n)); }
    void remove(const char *n) { s().erase(k(n)); }
    template <class T> T g(const char *n, T d) {
        auto i = s().find(k(n));
        if (i == s().end()) return d;
        T v;
        memcpy(&v, i->second.data(), sizeof v);
        return v;
    }
    template <class T> void p(const char *n, T v) { s()[k(n)] = std::string((char *)&v, sizeof v); }
    uint8_t getUChar(const char *n, uint8_t d = 0) { return g(n, d); }
    void putUChar(const char *n, uint8_t v) { p(n, v); }
    uint16_t getUShort(const char *n, uint16_t d) { return g(n, d); }
    void putUShort(const char *n, uint16_t v) { p(n, v); }
    int getInt(const char *n, int d) { return g(n, d); }
    void putInt(const char *n, int v) { p(n, v); }
    bool getBool(const char *n, bool d) { return g(n, d); }
    void putBool(const char *n, bool v) { p(n, v); }
    float getFloat(const char *n, float d) { return g(n, d); }
    void putFloat(const char *n, float v) { p(n, v); }
    String getString(const char *n, const char *d) {
        auto i = s().find(k(n));
        return i == s().end() ? String(d) : String(i->second);
    }
    void putString(const char *n, const String &v) { s()[k(n)] = v; }
    size_t getBytesLength(const char *n) {
        auto i = s().find(k(n));
        return i == s().end() ? 0 : i->second.size();
    }
    void getBytes(const char *n, void *b, size_t l) { memcpy(b, s()[k(n)].data(), l); }
    void putBytes(const char *n, const void *b, size_t l) { s()[k(n)] = std::string((const char *)b, l); }
};
