#pragma once
#include <map>
#include <string>
#include <cstdint>
#define EXP extern "C" __attribute__((visibility("default")))
EXP uint32_t host_millis();
EXP void host_delay(int dev, uint32_t ms);
EXP void host_send(int dev, unsigned long id, unsigned char len, const unsigned char *b);
EXP bool host_recv(int dev, unsigned long *id, unsigned char *len, unsigned char *b);
EXP void host_log(int dev, const char *s);
EXP void *host_store(int dev); // std::map<string,string>
EXP bool host_fs_fail(int dev);
EXP long host_fs_room(int dev);
EXP bool host_i2c_ok(int dev);
EXP uint8_t *host_tca(int dev);
EXP bool host_live(int dev, int ch);
EXP void host_ui(int dev, int i, int st);
EXP void host_alert(int dev, const char *t);
EXP uint32_t host_epoch();
EXP void host_wake(int dev);
EXP void host_buzz(int dev, bool on);
extern "C" int DEV;
typedef std::map<std::string, std::string> Store;
EXP int host_rtc(int dev);
EXP int host_reset(int dev);
EXP void host_words(int dev, const char *t);
EXP int host_bmv(int dev);
