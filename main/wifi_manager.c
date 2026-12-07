#include "wifi_manager.h"
#include "app_config.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"

static const char *TAG = "wifi_mgr";

#define STA_MAX_QUICK_RETRIES   3
#define BG_RECONNECT_MS         45000

static SemaphoreHandle_t s_mutex = NULL;
static esp_netif_t *s_sta_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;

static wifi_mgr_status_t s_status;
static int s_retry_count = 0;
static bool s_manual_connect = false;

static void apply_ap_config(const char *ap_pass)
{
    wifi_config_t ap_cfg = {
        .ap = {
            .ssid = WIFI_MGR_AP_SSID,
            .ssid_len = strlen(WIFI_MGR_AP_SSID),
            .channel = 1,
            .max_connection = 4,
            .authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    const char *pass = (ap_pass && strlen(ap_pass) >= 8) ? ap_pass : "mag32000";
    strlcpy((char *)ap_cfg.ap.password, pass, sizeof(ap_cfg.ap.password));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
}

static void start_sta_with_creds(const char *ssid, const char *pass)
{
    wifi_config_t sta_cfg = {0};
    strlcpy((char *)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid));
    strlcpy((char *)sta_cfg.sta.password, pass ? pass : "", sizeof(sta_cfg.sta.password));
    sta_cfg.sta.threshold.authmode = (pass && pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta_cfg.sta.pmf_cfg.capable = true;
    sta_cfg.sta.pmf_cfg.required = false;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_status.sta_connecting = true;
    s_status.sta_connected = false;
    strlcpy(s_status.sta_ssid, ssid, sizeof(s_status.sta_ssid));
    s_status.last_error[0] = '\0';
    xSemaphoreGive(s_mutex);

    s_retry_count = 0;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    esp_wifi_connect();
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT) {
        switch (event_id) {
        case WIFI_EVENT_STA_START:
            ESP_LOGI(TAG, "WIFI_EVENT_STA_START");
            break;

        case WIFI_EVENT_STA_DISCONNECTED: {
            wifi_event_sta_disconnected_t *disc = (wifi_event_sta_disconnected_t *)event_data;
            ESP_LOGW(TAG, "STA disconnected (reason=%d, retry=%d)", disc->reason, s_retry_count);

            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_status.sta_connected = false;
            s_status.sta_ip[0] = '\0';
            s_status.rssi = 0;
            xSemaphoreGive(s_mutex);

            if (s_retry_count < STA_MAX_QUICK_RETRIES) {
                s_retry_count++;
                esp_wifi_connect();
            } else {
                xSemaphoreTake(s_mutex, portMAX_DELAY);
                s_status.sta_connecting = false;
                snprintf(s_status.last_error, sizeof(s_status.last_error),
                         "Disconnected (reason %d)", disc->reason);
                xSemaphoreGive(s_mutex);
                s_manual_connect = false;
            }
            break;
        }

        case WIFI_EVENT_AP_START:
            ESP_LOGI(TAG, "Hotspot started: SSID=%s, IP=192.168.4.1 (WPA2)", WIFI_MGR_AP_SSID);
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_status.ap_active = true;
            xSemaphoreGive(s_mutex);
            break;

        case WIFI_EVENT_AP_STOP:
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_status.ap_active = false;
            xSemaphoreGive(s_mutex);
            break;

        default:
            break;
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        char ip_str[16];
        esp_ip4addr_ntoa(&event->ip_info.ip, ip_str, sizeof(ip_str));

        wifi_ap_record_t ap_info;
        int8_t rssi = 0;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            rssi = ap_info.rssi;
        }

        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_status.sta_connected = true;
        s_status.sta_connecting = false;
        s_status.rssi = rssi;
        strlcpy(s_status.sta_ip, ip_str, sizeof(s_status.sta_ip));
        s_status.last_error[0] = '\0';
        xSemaphoreGive(s_mutex);

        s_retry_count = 0;
        s_manual_connect = false;
        ESP_LOGI(TAG, "STA got DHCP IP: %s (RSSI: %d dBm)", ip_str, rssi);
    }
}

static bool try_best_remembered_network(void)
{
    app_config_t cfg;
    app_config_get(&cfg);
    if (!cfg.wifi_configured && cfg.saved_count == 0) {
        return false;
    }

    wifi_scan_entry_t aps[WIFI_MGR_MAX_SCAN_APS];
    uint16_t count = 0;
    if (wifi_manager_scan(aps, WIFI_MGR_MAX_SCAN_APS, &count) != ESP_OK || count == 0) {
        if (cfg.wifi_ssid[0] != '\0') {
            start_sta_with_creds(cfg.wifi_ssid, cfg.wifi_pass);
            return true;
        }
        return false;
    }

    int best_idx = -1;
    int8_t best_rssi = -127;
    const char *best_ssid = NULL;
    const char *best_pass = NULL;

    for (uint16_t s = 0; s < count; s++) {
        for (int i = 0; i < cfg.saved_count; i++) {
            if (strcmp(aps[s].ssid, cfg.saved_networks[i].ssid) == 0 && aps[s].rssi > best_rssi) {
                best_rssi = aps[s].rssi;
                best_idx = i;
                best_ssid = cfg.saved_networks[i].ssid;
                best_pass = cfg.saved_networks[i].pass;
            }
        }
        if (cfg.wifi_ssid[0] != '\0' && strcmp(aps[s].ssid, cfg.wifi_ssid) == 0 && aps[s].rssi > best_rssi) {
            best_rssi = aps[s].rssi;
            best_idx = 0;
            best_ssid = cfg.wifi_ssid;
            best_pass = cfg.wifi_pass;
        }
    }

    if (best_idx >= 0 && best_ssid) {
        ESP_LOGI(TAG, "Found remembered network '%s' (%d dBm), connecting...", best_ssid, best_rssi);
        start_sta_with_creds(best_ssid, best_pass);
        return true;
    }
    return false;
}

static void wifi_bg_monitor_task(void *arg)
{
    (void)arg;
    app_config_t cfg;
    app_config_get(&cfg);
    if (cfg.wifi_configured || cfg.saved_count > 0) {
        try_best_remembered_network();
    }

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(BG_RECONNECT_MS));
        wifi_mgr_status_t st;
        wifi_manager_get_status(&st);
        if (!st.sta_connected && !st.sta_connecting && !s_manual_connect) {
            app_config_get(&cfg);
            if (cfg.wifi_configured || cfg.saved_count > 0) {
                try_best_remembered_network();
            }
        }
    }
}

esp_err_t wifi_manager_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    memset(&s_status, 0, sizeof(s_status));
    strlcpy(s_status.ap_ip, "192.168.4.1", sizeof(s_status.ap_ip));

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    app_config_t cfg;
    app_config_get(&cfg);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    apply_ap_config(cfg.ap_pass);
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_max_tx_power(80);

    xTaskCreate(wifi_bg_monitor_task, "wifi_bg", 8192, NULL, 5, NULL);
    return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *pass, bool remember)
{
    if (!ssid || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    s_manual_connect = true;
    app_config_save_wifi(ssid, pass, true, remember);
    start_sta_with_creds(ssid, pass);
    return ESP_OK;
}

esp_err_t wifi_manager_update_ap_pass(const char *new_pass)
{
    if (!new_pass || strlen(new_pass) < 8) {
        return ESP_ERR_INVALID_ARG;
    }
    apply_ap_config(new_pass);
    return ESP_OK;
}

void wifi_manager_get_status(wifi_mgr_status_t *out)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_mutex);
}

esp_err_t wifi_manager_scan(wifi_scan_entry_t *out_list, uint16_t max_entries, uint16_t *out_count)
{
    if (!out_list || !out_count || max_entries == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_count = 0;

    wifi_scan_config_t scan_cfg = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };

    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    if (err != ESP_OK) {
        return err;
    }

    uint16_t ap_num = max_entries;
    wifi_ap_record_t *records = calloc(ap_num, sizeof(wifi_ap_record_t));
    if (!records) {
        esp_wifi_scan_stop();
        return ESP_ERR_NO_MEM;
    }

    err = esp_wifi_scan_get_ap_records(&ap_num, records);
    if (err == ESP_OK) {
        uint16_t n = (ap_num < max_entries) ? ap_num : max_entries;
        for (uint16_t i = 0; i < n; i++) {
            strlcpy(out_list[i].ssid, (const char *)records[i].ssid, sizeof(out_list[i].ssid));
            out_list[i].rssi = records[i].rssi;
            out_list[i].authmode = records[i].authmode;
        }
        *out_count = n;
    }
    free(records);
    return err;
}
