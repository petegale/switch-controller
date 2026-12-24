#pragma once
#include <Arduino.h>
#include <map>
#include <string>
static std::map<std::string, std::string> FSs;
static int lost = 0; // lost: moments when neither file could be read back
struct File {
    std::string p, d;
    bool w = false, ok = false;
    size_t pos = 0;
    operator bool() const { return ok; }
    size_t size() { return d.size(); }
    size_t write(const uint8_t *b, size_t n) {
        d.append((const char *)b, n);
        return n;
    }
    size_t read(uint8_t *b, size_t n) {
        n = std::min(n, d.size() - pos);
        memcpy(b, d.data() + pos, n);
        pos += n;
        return n;
    }
    void close() {
        if (w) FSs[p] = d;
    }
};
struct FS {
    File open(const char *p, const char *m) {
        File f;
        f.p = p;
        f.w = *m == 'w';
        f.ok = f.w || FSs.count(p);
        if (!f.w && f.ok) f.d = FSs[p];
        return f;
    }
    bool exists(const char *p) { return FSs.count(p); }
    bool remove(const char *p) {
        bool r = FSs.erase(p);
        if (std::string(p) == "/hist.bin") lost++;
        return r;
    }
    bool rename(const char *a, const char *b) {
        FSs[b] = FSs[a];
        FSs.erase(a);
        return true;
    }
};
static FS LittleFS;
