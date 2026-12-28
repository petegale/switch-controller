#include <Arduino.h>
#include <n2k_twai.h>
#include <LittleFS.h>
#include <Wire.h>
EXP int DEV;
int DEV = 0;
HWSerial Serial;
ESPc ESP;
FS LittleFS;
TW Wire;
extern "C" uint32_t millis() { return host_millis(); }
extern "C" void delay(uint32_t m) { host_delay(DEV, m); }
tNMEA2000_twai::tNMEA2000_twai(int a, int b) : tNMEA2000(), txPin_(a), rxPin_(b) {}
bool tNMEA2000_twai::CANOpen() {
    state_ = RUNNING;
    return true;
}
void tNMEA2000_twai::checkBus() {}
bool tNMEA2000_twai::CANSendFrame(unsigned long id, unsigned char l, const unsigned char *b, bool) {
    host_send(DEV, id, l, b);
    return true;
}
bool tNMEA2000_twai::CANGetFrame(unsigned long &id, unsigned char &l, unsigned char *b) { return host_recv(DEV, &id, &l, b); }
void setup();
void loop();
EXP void dev_setup() { setup(); }
EXP void dev_loop() { loop(); }
#ifdef IS_SU
#include "config.h"
void pinMode(int, int) {}
int digitalRead(int p) {
    for (int i = 0; i < 8; i++)
        if (PIN_DI[i] == p) return !host_live(DEV, i);
    if (p == PIN_SENSE_OFF) return !(*(Store *)host_store(DEV)).count("jumper");
    return p == ID_SENSE_PINS[0] && DEV == 1 ? 0 : 1;
}
#else
void pinMode(int, int) {}
int digitalRead(int) { return 1; }
#endif
