#pragma once
#include <Arduino.h>
struct File : Print {
    std::string path, data;
    bool w = false, ok = false;
    operator bool() const { return ok; }
    String readString() { return String(data); }
    size_t size() { return data.size(); }
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t *b, size_t n) override {
        long room = host_fs_room(DEV) - (long)data.size();
        if (room < (long)n) n = room > 0 ? room : 0;
        data.append((const char *)b, n);
        return n;
    }
    void close() {
        if (w) (*(Store *)host_store(DEV))["f:" + path] = data;
        w = false;
    }
};
struct FS {
    Store &s() { return *(Store *)host_store(DEV); }
    bool begin(bool = false) { return true; }
    bool exists(const char *p) { return s().count(std::string("f:") + p); }
    bool remove(const char *p) { return s().erase(std::string("f:") + p); }
    bool rename(const char *a, const char *b) {
        auto i = s().find(std::string("f:") + a);
        if (i == s().end()) return false;
        std::string d = i->second;
        s().erase(i);
        s()[std::string("f:") + b] = d;
        return true;
    }
    File open(const char *p, const char *m = "r") {
        File f;
        f.path = p;
        if (*m == 'w') {
            f.ok = !host_fs_fail(DEV);
            f.w = f.ok;
            return f;
        }
        auto i = s().find(std::string("f:") + p);
        if (i != s().end()) {
            f.ok = true;
            f.data = i->second;
        }
        return f;
    }
};
extern FS LittleFS;
