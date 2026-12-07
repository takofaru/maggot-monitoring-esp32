#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define APP_WIFI_SSID_MAX       33
#define APP_WIFI_PASS_MAX       65
#define APP_MAX_SAVED_NETWORKS  3
#define APP_MQTT_HOST_MAX       128
#define APP_MQTT_USER_MAX       64
#define APP_MQTT_PASS_MAX       64
#define APP_MQTT_TOPIC_MAX      64
#define APP_PHASE_NAME_MAX      16

typedef struct {
    char ssid[APP_WIFI_SSID_MAX];
    char pass[APP_WIFI_PASS_MAX];
} wifi_credential_t;

typedef struct {
    char wifi_ssid[APP_WIFI_SSID_MAX];
    char wifi_pass[APP_WIFI_PASS_MAX];
    bool wifi_configured;
    char ap_pass[APP_WIFI_PASS_MAX];

    wifi_credential_t saved_networks[APP_MAX_SAVED_NETWORKS];
    uint8_t saved_count;

    char mqtt_host[APP_MQTT_HOST_MAX];
    uint16_t mqtt_port;
    bool mqtt_tls;
    char mqtt_user[APP_MQTT_USER_MAX];
    char mqtt_pass[APP_MQTT_PASS_MAX];
    char mqtt_pub_topic[APP_MQTT_TOPIC_MAX];
    char mqtt_sub_topic[APP_MQTT_TOPIC_MAX];

    bool phase_override; // true when set via MQTT or Web UI
    char phase_name[APP_PHASE_NAME_MAX];
    float temp_min;
    float temp_max;
    float humid_min;
    float humid_max;

    uint32_t publish_interval_ms;
    uint32_t lcd_interval_ms;
    uint32_t age_offset_days;
} app_config_t;

typedef struct {
    float temperature;
    float humidity;
    bool sensor_ok;
    bool normal;
    uint32_t age_days;
    char phase[APP_PHASE_NAME_MAX];
    float temp_min;
    float temp_max;
    float humid_min;
    float humid_max;
} app_runtime_state_t;

esp_err_t app_config_init(void);
void app_config_get(app_config_t *out);
esp_err_t app_config_save(const app_config_t *cfg);
esp_err_t app_config_save_wifi(const char *ssid, const char *pass, bool configured, bool remember);
esp_err_t app_config_forget_wifi(const char *ssid);

void app_runtime_set(const app_runtime_state_t *st);
void app_runtime_get(app_runtime_state_t *out);

bool app_normalize_phase(const char *input, char *out, size_t out_len);
const char *app_phase_for_age(uint32_t age_days);
void app_phase_defaults(const char *phase, float *t_min, float *t_max, float *h_min, float *h_max);

#ifdef __cplusplus
}
#endif
