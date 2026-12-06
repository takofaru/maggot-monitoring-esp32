#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_MGR_AP_SSID        "Maggot-ESP32-Setup"
#define WIFI_MGR_MAX_SCAN_APS   16

typedef struct {
    bool sta_connected;
    bool sta_connecting;
    bool ap_active;
    char sta_ssid[33];
    char sta_ip[16];
    char ap_ip[16];
    int8_t rssi;
    char last_error[64];
} wifi_mgr_status_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t authmode;
} wifi_scan_entry_t;

esp_err_t wifi_manager_init(void);
esp_err_t wifi_manager_connect(const char *ssid, const char *pass, bool remember);
esp_err_t wifi_manager_update_ap_pass(const char *new_pass);
void wifi_manager_get_status(wifi_mgr_status_t *out);
esp_err_t wifi_manager_scan(wifi_scan_entry_t *out_list, uint16_t max_entries, uint16_t *out_count);

#ifdef __cplusplus
}
#endif
