#pragma once
enum esp_reset_reason_t { ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_BROWNOUT = 9 };
#include "host.h"
static inline esp_reset_reason_t esp_reset_reason() { return (esp_reset_reason_t)host_reset(DEV); }
