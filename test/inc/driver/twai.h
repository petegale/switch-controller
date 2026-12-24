#pragma once
#include <cstdint>
#include <cstring>
typedef int esp_err_t;
typedef int gpio_num_t;
enum { ESP_OK = 0, ESP_FAIL = -1 };
enum twai_state_t { TWAI_STATE_STOPPED, TWAI_STATE_RUNNING, TWAI_STATE_BUS_OFF, TWAI_STATE_RECOVERING };
enum { TWAI_MODE_NORMAL };
struct twai_message_t {
    uint32_t extd : 1, rtr : 1;
    uint32_t identifier;
    uint8_t data_length_code;
    uint8_t data[8];
};
struct twai_status_info_t {
    twai_state_t state;
    uint32_t msgs_to_tx, msgs_to_rx, tx_error_counter;
};
struct twai_general_config_t {
    int tx_queue_len, rx_queue_len;
    uint32_t alerts_enabled;
};
enum { TWAI_ALERT_TX_SUCCESS = 2 };
esp_err_t twai_read_alerts(uint32_t *, int);
struct twai_timing_config_t {};
struct twai_filter_config_t {};
#define TWAI_GENERAL_CONFIG_DEFAULT(a, b, c) {0, 0, 0}
#define TWAI_TIMING_CONFIG_250KBITS()                                                                                            \
    {                                                                                                                            \
    }
#define TWAI_FILTER_CONFIG_ACCEPT_ALL()                                                                                          \
    {                                                                                                                            \
    }
esp_err_t twai_driver_install(void *, void *, void *);
esp_err_t twai_start();
esp_err_t twai_stop();
esp_err_t twai_driver_uninstall();
esp_err_t twai_get_status_info(twai_status_info_t *);
esp_err_t twai_clear_transmit_queue();
esp_err_t twai_transmit(const twai_message_t *, int);
esp_err_t twai_receive(twai_message_t *, int);
esp_err_t twai_initiate_recovery();
