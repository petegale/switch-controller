// A pretend Bluetooth: remembers whether it's on and listening
#pragma once
#include <string>
inline bool bleOn = false, bleScanning = false, bleFails = false;
struct NimBLEAdvertisedDevice {
    bool haveManufacturerData() const { return false; }
    std::string getManufacturerData() const { return ""; }
};
struct NimBLEScanResults {};
struct NimBLEScanCallbacks {
    virtual void onResult(const NimBLEAdvertisedDevice *) {}
    virtual void onScanEnd(const NimBLEScanResults &, int) {}
};
struct NimBLEScan {
    NimBLEScanCallbacks *cb = nullptr;
    void setScanCallbacks(NimBLEScanCallbacks *c, bool) { cb = c; }
    void setActiveScan(bool) {}
    void setInterval(int) {}
    void setWindow(int) {}
    void setMaxResults(int) {}
    bool start(int, bool, bool) { return bleScanning = bleOn; }
    bool stop() { bleScanning = false; if (cb) cb->onScanEnd({}, 0); return true; }
};
inline NimBLEScan bleScan;
struct NimBLEDevice {
    static bool init(const char *) { return bleOn = !bleFails; }
    static bool deinit(bool) { if (bleScanning) return false; bleOn = false; bleScan.cb = nullptr; return true; }
    static NimBLEScan *getScan() { return &bleScan; }
};
