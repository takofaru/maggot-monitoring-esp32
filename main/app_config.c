#include "app_config.h"

#include <ctype.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"

static const char *TAG = "app_config";
static const char *NVS_NAMESPACE = "maggot_cfg";

static SemaphoreHandle_t s_cfg_mutex = NULL;
static app_config_t s_cfg;
static app_runtime_state_t s_runtime;

static void set_defaults(app_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->wifi_configured = false;
    strlcpy(cfg->ap_pass, "mag32000", sizeof(cfg->ap_pass));
    cfg->saved_count = 0;

    cfg->mqtt_host[0] = '\0';
    cfg->mqtt_port = 1883;
    cfg->mqtt_tls = false;
    cfg->mqtt_user[0] = '\0';
    cfg->mqtt_pass[0] = '\0';
    cfg->mqtt_pub_topic[0] = '\0';
    cfg->mqtt_sub_topic[0] = '\0';

    cfg->phase_override = false;
    strlcpy(cfg->phase_name, "Penetasan", sizeof(cfg->phase_name));
    cfg->temp_min = 27.0f;
    cfg->temp_max = 40.0f;
    cfg->humid_min = 60.0f;
    cfg->humid_max = 80.0f;

    cfg->publish_interval_ms = 5000;
    cfg->lcd_interval_ms = 3000;
    cfg->age_offset_days = 0;
}

static void load_str(nvs_handle_t h, const char *key, char *dst, size_t max_len)
{
    size_t len = max_len;
    nvs_get_str(h, key, dst, &len);
}

esp_err_t app_config_init(void)
{
    if (!s_cfg_mutex) {
        s_cfg_mutex = xSemaphoreCreateMutex();
    }

    set_defaults(&s_cfg);
    memset(&s_runtime, 0, sizeof(s_runtime));
    strlcpy(s_runtime.phase, s_cfg.phase_name, sizeof(s_runtime.phase));
    s_runtime.temp_min = s_cfg.temp_min;
    s_runtime.temp_max = s_cfg.temp_max;
    s_runtime.humid_min = s_cfg.humid_min;
    s_runtime.humid_max = s_cfg.humid_max;

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "No saved config in NVS, using defaults (hotspot-first)");
        return ESP_OK;
    } else if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed (%s), using defaults", esp_err_to_name(err));
        return err;
    }

    uint8_t u8 = 0;
    uint16_t u16 = 0;
    uint32_t u32 = 0;
    size_t blob_len = 0;

    load_str(h, "wifi_ssid", s_cfg.wifi_ssid, sizeof(s_cfg.wifi_ssid));
    load_str(h, "wifi_pass", s_cfg.wifi_pass, sizeof(s_cfg.wifi_pass));
    if (nvs_get_u8(h, "wifi_cfg", &u8) == ESP_OK) {
        s_cfg.wifi_configured = (u8 != 0);
    }
    load_str(h, "ap_pass", s_cfg.ap_pass, sizeof(s_cfg.ap_pass));
    if (strlen(s_cfg.ap_pass) < 8) {
        strlcpy(s_cfg.ap_pass, "mag32000", sizeof(s_cfg.ap_pass));
    }

    if (nvs_get_u8(h, "saved_cnt", &u8) == ESP_OK) {
        s_cfg.saved_count = (u8 <= APP_MAX_SAVED_NETWORKS) ? u8 : APP_MAX_SAVED_NETWORKS;
    }

    if (nvs_get_u8(h, "mqtt_tls", &u8) == ESP_OK) {
        s_cfg.mqtt_tls = (u8 != 0);
    } else {
        s_cfg.mqtt_tls = (s_cfg.mqtt_port == 8883);
    }

    blob_len = sizeof(s_cfg.saved_networks);
    if (nvs_get_blob(h, "saved_nets", s_cfg.saved_networks, &blob_len) != ESP_OK) {
        s_cfg.saved_count = 0;
    }

    load_str(h, "mqtt_host", s_cfg.mqtt_host, sizeof(s_cfg.mqtt_host));
    if (nvs_get_u16(h, "mqtt_port", &u16) == ESP_OK) {
        s_cfg.mqtt_port = u16;
    }
    load_str(h, "mqtt_user", s_cfg.mqtt_user, sizeof(s_cfg.mqtt_user));
    load_str(h, "mqtt_pass", s_cfg.mqtt_pass, sizeof(s_cfg.mqtt_pass));
    load_str(h, "mqtt_pub", s_cfg.mqtt_pub_topic, sizeof(s_cfg.mqtt_pub_topic));
    load_str(h, "mqtt_sub", s_cfg.mqtt_sub_topic, sizeof(s_cfg.mqtt_sub_topic));

    if (nvs_get_u8(h, "phase_ovr", &u8) == ESP_OK) {
        s_cfg.phase_override = (u8 != 0);
    }
    load_str(h, "phase_name", s_cfg.phase_name, sizeof(s_cfg.phase_name));

    blob_len = sizeof(float);
    nvs_get_blob(h, "temp_min", &s_cfg.temp_min, &blob_len);
    blob_len = sizeof(float);
    nvs_get_blob(h, "temp_max", &s_cfg.temp_max, &blob_len);
    blob_len = sizeof(float);
    nvs_get_blob(h, "hum_min", &s_cfg.humid_min, &blob_len);
    blob_len = sizeof(float);
    nvs_get_blob(h, "hum_max", &s_cfg.humid_max, &blob_len);

    if (nvs_get_u32(h, "pub_int", &u32) == ESP_OK && u32 >= 1000) {
        s_cfg.publish_interval_ms = u32;
    }
    if (nvs_get_u32(h, "lcd_int", &u32) == ESP_OK && u32 >= 1000) {
        s_cfg.lcd_interval_ms = u32;
    }
    if (nvs_get_u32(h, "age_off", &u32) == ESP_OK) {
        s_cfg.age_offset_days = u32;
    }

    nvs_close(h);
    ESP_LOGI(TAG, "Loaded config (wifi_cfg=%d, ssid='%s', remembered=%u)",
             s_cfg.wifi_configured, s_cfg.wifi_ssid, s_cfg.saved_count);
    return ESP_OK;
}

void app_config_get(app_config_t *out)
{
    xSemaphoreTake(s_cfg_mutex, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_cfg_mutex);
}

static esp_err_t persist_config(const app_config_t *cfg)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }

    nvs_set_str(h, "wifi_ssid", cfg->wifi_ssid);
    nvs_set_str(h, "wifi_pass", cfg->wifi_pass);
    nvs_set_u8(h, "wifi_cfg", cfg->wifi_configured ? 1 : 0);
    nvs_set_str(h, "ap_pass", cfg->ap_pass);
    nvs_set_u8(h, "saved_cnt", cfg->saved_count);
    nvs_set_blob(h, "saved_nets", cfg->saved_networks, sizeof(cfg->saved_networks));

    nvs_set_str(h, "mqtt_host", cfg->mqtt_host);
    nvs_set_u16(h, "mqtt_port", cfg->mqtt_port);
    nvs_set_u8(h, "mqtt_tls", cfg->mqtt_tls ? 1 : 0);
    nvs_set_str(h, "mqtt_user", cfg->mqtt_user);
    nvs_set_str(h, "mqtt_pass", cfg->mqtt_pass);
    nvs_set_str(h, "mqtt_pub", cfg->mqtt_pub_topic);
    nvs_set_str(h, "mqtt_sub", cfg->mqtt_sub_topic);

    nvs_set_u8(h, "phase_ovr", cfg->phase_override ? 1 : 0);
    nvs_set_str(h, "phase_name", cfg->phase_name);
    nvs_set_blob(h, "temp_min", &cfg->temp_min, sizeof(float));
    nvs_set_blob(h, "temp_max", &cfg->temp_max, sizeof(float));
    nvs_set_blob(h, "hum_min", &cfg->humid_min, sizeof(float));
    nvs_set_blob(h, "hum_max", &cfg->humid_max, sizeof(float));

    nvs_set_u32(h, "pub_int", cfg->publish_interval_ms);
    nvs_set_u32(h, "lcd_int", cfg->lcd_interval_ms);
    nvs_set_u32(h, "age_off", cfg->age_offset_days);

    err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t app_config_save(const app_config_t *cfg)
{
    xSemaphoreTake(s_cfg_mutex, portMAX_DELAY);
    s_cfg = *cfg;
    esp_err_t err = persist_config(&s_cfg);
    xSemaphoreGive(s_cfg_mutex);
    return err;
}

static void upsert_saved_network(app_config_t *cfg, const char *ssid, const char *pass)
{
    if (!ssid || ssid[0] == '\0') {
        return;
    }

    int found = -1;
    for (int i = 0; i < cfg->saved_count; i++) {
        if (strcmp(cfg->saved_networks[i].ssid, ssid) == 0) {
            found = i;
            break;
        }
    }

    int move_to_end = (found >= 0) ? found : ((cfg->saved_count < APP_MAX_SAVED_NETWORKS) ? cfg->saved_count : APP_MAX_SAVED_NETWORKS - 1);
    for (int i = move_to_end; i > 0; i--) {
        cfg->saved_networks[i] = cfg->saved_networks[i - 1];
    }

    strlcpy(cfg->saved_networks[0].ssid, ssid, sizeof(cfg->saved_networks[0].ssid));
    strlcpy(cfg->saved_networks[0].pass, pass ? pass : "", sizeof(cfg->saved_networks[0].pass));

    if (found < 0 && cfg->saved_count < APP_MAX_SAVED_NETWORKS) {
        cfg->saved_count++;
    }
}

esp_err_t app_config_save_wifi(const char *ssid, const char *pass, bool configured, bool remember)
{
    xSemaphoreTake(s_cfg_mutex, portMAX_DELAY);
    strlcpy(s_cfg.wifi_ssid, ssid ? ssid : "", sizeof(s_cfg.wifi_ssid));
    strlcpy(s_cfg.wifi_pass, pass ? pass : "", sizeof(s_cfg.wifi_pass));
    s_cfg.wifi_configured = configured;
    if (remember && ssid && ssid[0] != '\0') {
        upsert_saved_network(&s_cfg, ssid, pass);
    }
    esp_err_t err = persist_config(&s_cfg);
    xSemaphoreGive(s_cfg_mutex);
    return err;
}

esp_err_t app_config_forget_wifi(const char *ssid)
{
    if (!ssid || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_cfg_mutex, portMAX_DELAY);
    for (int i = 0; i < s_cfg.saved_count; i++) {
        if (strcmp(s_cfg.saved_networks[i].ssid, ssid) == 0) {
            for (int j = i; j < s_cfg.saved_count - 1; j++) {
                s_cfg.saved_networks[j] = s_cfg.saved_networks[j + 1];
            }
            s_cfg.saved_count--;
            memset(&s_cfg.saved_networks[s_cfg.saved_count], 0, sizeof(wifi_credential_t));
            break;
        }
    }
    if (strcmp(s_cfg.wifi_ssid, ssid) == 0) {
        s_cfg.wifi_ssid[0] = '\0';
        s_cfg.wifi_pass[0] = '\0';
        s_cfg.wifi_configured = (s_cfg.saved_count > 0);
        if (s_cfg.saved_count > 0) {
            strlcpy(s_cfg.wifi_ssid, s_cfg.saved_networks[0].ssid, sizeof(s_cfg.wifi_ssid));
            strlcpy(s_cfg.wifi_pass, s_cfg.saved_networks[0].pass, sizeof(s_cfg.wifi_pass));
        }
    }
    esp_err_t err = persist_config(&s_cfg);
    xSemaphoreGive(s_cfg_mutex);
    return err;
}

void app_runtime_set(const app_runtime_state_t *st)
{
    xSemaphoreTake(s_cfg_mutex, portMAX_DELAY);
    s_runtime = *st;
    xSemaphoreGive(s_cfg_mutex);
}

void app_runtime_get(app_runtime_state_t *out)
{
    xSemaphoreTake(s_cfg_mutex, portMAX_DELAY);
    *out = s_runtime;
    xSemaphoreGive(s_cfg_mutex);
}

static int strcasecmp_ascii(const char *a, const char *b)
{
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) {
            return ca - cb;
        }
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

bool app_normalize_phase(const char *input, char *out, size_t out_len)
{
    if (!input || !out || out_len == 0) {
        return false;
    }
    while (*input && isspace((unsigned char)*input)) {
        input++;
    }
    size_t len = strlen(input);
    while (len > 0 && isspace((unsigned char)input[len - 1])) {
        len--;
    }
    char trimmed[APP_PHASE_NAME_MAX];
    if (len == 0 || len >= sizeof(trimmed)) {
        return false;
    }
    memcpy(trimmed, input, len);
    trimmed[len] = '\0';

    if (strcasecmp_ascii(trimmed, "penetasan") == 0) {
        strlcpy(out, "Penetasan", out_len);
        return true;
    }
    if (strcasecmp_ascii(trimmed, "pembesaran") == 0) {
        strlcpy(out, "Pembesaran", out_len);
        return true;
    }
    if (strcasecmp_ascii(trimmed, "prepupa") == 0) {
        strlcpy(out, "Prepupa", out_len);
        return true;
    }
    return false;
}

const char *app_phase_for_age(uint32_t age_days)
{
    if (age_days <= 3) {
        return "Penetasan";
    }
    if (age_days <= 14) {
        return "Pembesaran";
    }
    return "Prepupa";
}

void app_phase_defaults(const char *phase, float *t_min, float *t_max, float *h_min, float *h_max)
{
    if (strcmp(phase, "Penetasan") == 0) {
        *t_min = 27.0f;
        *t_max = 40.0f;
        *h_min = 60.0f;
        *h_max = 80.0f;
    } else if (strcmp(phase, "Pembesaran") == 0) {
        *t_min = 28.0f;
        *t_max = 32.0f;
        *h_min = 50.0f;
        *h_max = 70.0f;
    } else {
        *t_min = 26.0f;
        *t_max = 29.0f;
        *h_min = 40.0f;
        *h_max = 60.0f;
    }
}
