#include "mqtt_manager.h"
#include "app_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mqtt_client.h"
#include "esp_crt_bundle.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "cJSON.h"

static const char *TAG = "mqtt_mgr";

static esp_mqtt_client_handle_t s_client = NULL;
static bool s_connected = false;

static void handle_limit_message(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, len);
    if (!root) {
        ESP_LOGW(TAG, "Invalid JSON in MQTT limit message");
        return;
    }

    cJSON *j_phase = cJSON_GetObjectItemCaseSensitive(root, "phase_name");
    char norm_phase[APP_PHASE_NAME_MAX] = {0};
    if (!cJSON_IsString(j_phase) || !app_normalize_phase(j_phase->valuestring, norm_phase, sizeof(norm_phase))) {
        ESP_LOGW(TAG, "Unrecognized phase_name in MQTT message");
        cJSON_Delete(root);
        return;
    }

    app_config_t *cfg = malloc(sizeof(app_config_t));
    if (!cfg) {
        cJSON_Delete(root);
        return;
    }
    app_config_get(cfg);

    strlcpy(cfg->phase_name, norm_phase, sizeof(cfg->phase_name));
    cfg->phase_override = true;

    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "temp_min");
    if (cJSON_IsNumber(item)) cfg->temp_min = (float)item->valuedouble;

    item = cJSON_GetObjectItemCaseSensitive(root, "temp_max");
    if (cJSON_IsNumber(item)) cfg->temp_max = (float)item->valuedouble;

    item = cJSON_GetObjectItemCaseSensitive(root, "humid_min");
    if (cJSON_IsNumber(item)) cfg->humid_min = (float)item->valuedouble;

    item = cJSON_GetObjectItemCaseSensitive(root, "humid_max");
    if (cJSON_IsNumber(item)) cfg->humid_max = (float)item->valuedouble;

    app_config_save(cfg);
    ESP_LOGI(TAG, "Updated limits from MQTT: phase=%s, T=[%.1f..%.1f], H=[%.1f..%.1f]",
             cfg->phase_name, cfg->temp_min, cfg->temp_max, cfg->humid_min, cfg->humid_max);

    free(cfg);
    cJSON_Delete(root);
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)base;
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED: {
        s_connected = true;
        app_config_t *cfg = malloc(sizeof(app_config_t));
        if (cfg) {
            app_config_get(cfg);
            if (cfg->mqtt_sub_topic[0] != '\0') {
                int msg_id = esp_mqtt_client_subscribe(s_client, cfg->mqtt_sub_topic, 1);
                ESP_LOGI(TAG, "MQTT connected, subscribed to '%s' (msg_id=%d)", cfg->mqtt_sub_topic, msg_id);
            } else {
                ESP_LOGI(TAG, "MQTT connected (no subscribe topic configured)");
            }
            free(cfg);
        }
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "MQTT disconnected");
        break;
    case MQTT_EVENT_PUBLISHED:
        ESP_LOGI(TAG, "MQTT PUBACK received (msg_id=%d)", event->msg_id);
        break;
    case MQTT_EVENT_DATA:
        if (event->data && event->data_len > 0) {
            handle_limit_message(event->data, event->data_len);
        }
        break;
    case MQTT_EVENT_ERROR:
        if (event->error_handle) {
            ESP_LOGE(TAG, "MQTT error (type=%d, tls_err=0x%x, stack_err=0x%x, sock_errno=%d)",
                     event->error_handle->error_type,
                     event->error_handle->esp_tls_last_esp_err,
                     event->error_handle->esp_tls_stack_err,
                     event->error_handle->esp_transport_sock_errno);
        } else {
            ESP_LOGW(TAG, "MQTT error");
        }
        break;
    default:
        break;
    }
}

esp_err_t mqtt_manager_start(void)
{
    if (s_client) {
        return ESP_OK;
    }

    app_config_t *cfg = malloc(sizeof(app_config_t));
    if (!cfg) {
        return ESP_ERR_NO_MEM;
    }
    app_config_get(cfg);
    if (cfg->mqtt_host[0] == '\0') {
        free(cfg);
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    static char client_id[32];
    snprintf(client_id, sizeof(client_id), "maggot-esp32-%02x%02x%02x%02x",
             mac[2], mac[3], mac[4], mac[5]);

    bool use_tls = cfg->mqtt_tls || (cfg->mqtt_port == 8883);
    const char *scheme = use_tls ? "mqtts" : "mqtt";

    static char broker_uri[160];
    snprintf(broker_uri, sizeof(broker_uri), "%s://%s:%u", scheme, cfg->mqtt_host, cfg->mqtt_port);

    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = broker_uri,
        .credentials.client_id = client_id,
        .credentials.username = cfg->mqtt_user[0] ? cfg->mqtt_user : NULL,
        .credentials.authentication.password = cfg->mqtt_pass[0] ? cfg->mqtt_pass : NULL,
        .network.reconnect_timeout_ms = 5000,
    };

    if (use_tls) {
        mqtt_cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
    }

    ESP_LOGI(TAG, "Starting MQTT client: %s (client_id=%s)", broker_uri, client_id);
    s_client = esp_mqtt_client_init(&mqtt_cfg);
    free(cfg);

    if (!s_client) {
        return ESP_FAIL;
    }
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    return esp_mqtt_client_start(s_client);
}

esp_err_t mqtt_manager_restart(void)
{
    if (s_client) {
        s_connected = false;
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
    return mqtt_manager_start();
}

bool mqtt_manager_is_connected(void)
{
    return s_connected;
}

bool mqtt_manager_publish_sensor(float temp, float hum, const char *phase, uint32_t age_days)
{
    if (!s_client || !s_connected) {
        ESP_LOGW(TAG, "Skip publish: MQTT not connected");
        return false;
    }

    app_config_t *cfg = malloc(sizeof(app_config_t));
    if (!cfg) {
        return false;
    }
    app_config_get(cfg);

    if (cfg->mqtt_pub_topic[0] == '\0') {
        ESP_LOGW(TAG, "Skip publish: mqtt_pub_topic is empty");
        free(cfg);
        return false;
    }

    char payload[160];
    snprintf(payload, sizeof(payload),
             "{\"temperature\":%.1f,\"humidity\":%.1f,\"phase\":\"%s\",\"age_days\":%lu}",
             temp, hum, phase ? phase : "Penetasan", (unsigned long)age_days);

    int msg_id = esp_mqtt_client_publish(s_client, cfg->mqtt_pub_topic, payload, 0, 1, 0);
    ESP_LOGI(TAG, "Publish '%s' (msg_id=%d): %s", cfg->mqtt_pub_topic, msg_id, payload);

    free(cfg);
    return (msg_id >= 0);
}
