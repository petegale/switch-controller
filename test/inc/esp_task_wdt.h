#pragma once
struct esp_task_wdt_config_t {
    int timeout_ms;
    int idle_core_mask;
    bool trigger_panic;
};
inline void esp_task_wdt_reconfigure(void *) {}
