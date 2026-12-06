#include "web_server.h"
#include "web_ui.h"
#include "app_config.h"
#include "wifi_manager.h"
#include "mqtt_manager.h"

#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "cJSON.h"

static const char *TAG = "web_srv";
static httpd_handle_t s_server = NULL;

static bool ensure_hotspot_only(httpd_req_t *req)
{
    int sock = httpd_req_to_sockfd(req);
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    if (getsockname(sock, (struct sockaddr *)&ss, &len) == 0) {
        uint8_t ip4[4] = {0};
        bool have_ip4 = false;
        if (ss.ss_family == AF_INET) {
            uint32_t a = ntohl(((struct sockaddr_in *)&ss)->sin_addr.s_addr);
            ip4[0] = (a >> 24) & 0xFF;
            ip4[1] = (a >> 16) & 0xFF;
            ip4[2] = (a >> 8) & 0xFF;
            ip4[3] = a & 0xFF;
            have_ip4 = true;
        } else if (ss.ss_family == AF_INET6) {
            const uint8_t *b = ((struct sockaddr_in6 *)&ss)->sin6_addr.s6_addr;
            memcpy(ip4, b + 12, 4);
            have_ip4 = true;
        }
        if (have_ip4 && !(ip4[0] == 192 && ip4[1] == 168 && ip4[2] == 4 && ip4[3] == 1)) {
            httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Web interface is only accessible via Hotspot (192.168.4.1)");
            return false;
        }
    }
    return true;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!str) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, str);
    cJSON_free(str);
    return err;
}

static cJSON *read_json_body(httpd_req_t *req)
{
    int total = req->content_len;
    if (total <= 0 || total > 2048) {
        return NULL;
    }
    char *buf = malloc((size_t)total + 1);
    if (!buf) {
        return NULL;
    }
    int received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, buf + received, total - received);
        if (r <= 0) {
            free(buf);
            return NULL;
        }
        received += r;
    }
    buf[total] = '\0';
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    return root;
}

static esp_err_t handle_root(httpd_req_t *req)
{
    if (!ensure_hotspot_only(req)) return ESP_FAIL;
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, WEB_UI_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_status(httpd_req_t *req)
{
    if (!ensure_hotspot_only(req)) return ESP_FAIL;

    app_runtime_state_t rt;
    app_runtime_get(&rt);
    wifi_mgr_status_t w;
    wifi_manager_get_status(&w);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "temperature", rt.temperature);
    cJSON_AddNumberToObject(root, "humidity", rt.humidity);
    cJSON_AddBoolToObject(root, "sensor_ok", rt.sensor_ok);
    cJSON_AddBoolToObject(root, "normal", rt.normal);
    cJSON_AddNumberToObject(root, "age_days", rt.age_days);
    cJSON_AddStringToObject(root, "phase", rt.phase);
    cJSON_AddNumberToObject(root, "temp_min", rt.temp_min);
    cJSON_AddNumberToObject(root, "temp_max", rt.temp_max);
    cJSON_AddNumberToObject(root, "humid_min", rt.humid_min);
    cJSON_AddNumberToObject(root, "humid_max", rt.humid_max);
    cJSON_AddBoolToObject(root, "mqtt_connected", mqtt_manager_is_connected());

    cJSON *wifi = cJSON_AddObjectToObject(root, "wifi");
    cJSON_AddBoolToObject(wifi, "sta_connected", w.sta_connected);
    cJSON_AddBoolToObject(wifi, "sta_connecting", w.sta_connecting);
    cJSON_AddBoolToObject(wifi, "ap_active", w.ap_active);
    cJSON_AddStringToObject(wifi, "sta_ssid", w.sta_ssid);
    cJSON_AddStringToObject(wifi, "sta_ip", w.sta_ip);
    cJSON_AddStringToObject(wifi, "ap_ip", w.ap_ip);
    cJSON_AddNumberToObject(wifi, "rssi", w.rssi);
    cJSON_AddStringToObject(wifi, "last_error", w.last_error);

    return send_json(req, root);
}

static esp_err_t handle_get_config(httpd_req_t *req)
{
    if (!ensure_hotspot_only(req)) return ESP_FAIL;

    app_config_t cfg;
    app_config_get(&cfg);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "wifi_ssid", cfg.wifi_ssid);
    cJSON_AddBoolToObject(root, "wifi_configured", cfg.wifi_configured);
    cJSON_AddStringToObject(root, "ap_pass", cfg.ap_pass);

    cJSON *saved = cJSON_AddArrayToObject(root, "saved_networks");
    for (int i = 0; i < cfg.saved_count; i++) {
        cJSON_AddItemToArray(saved, cJSON_CreateString(cfg.saved_networks[i].ssid));
    }

    cJSON_AddNumberToObject(root, "publish_interval_ms", cfg.publish_interval_ms);
    cJSON_AddNumberToObject(root, "lcd_interval_ms", cfg.lcd_interval_ms);

    cJSON_AddStringToObject(root, "mqtt_host", cfg.mqtt_host);
    cJSON_AddNumberToObject(root, "mqtt_port", cfg.mqtt_port);
    cJSON_AddStringToObject(root, "mqtt_user", cfg.mqtt_user);
    cJSON_AddStringToObject(root, "mqtt_pass", cfg.mqtt_pass);
    cJSON_AddStringToObject(root, "mqtt_pub_topic", cfg.mqtt_pub_topic);
    cJSON_AddStringToObject(root, "mqtt_sub_topic", cfg.mqtt_sub_topic);

    return send_json(req, root);
}

static void copy_json_str(cJSON *obj, const char *key, char *dst, size_t max_len)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(it) && it->valuestring) {
        strlcpy(dst, it->valuestring, max_len);
    }
}

static esp_err_t handle_post_config(httpd_req_t *req)
{
    if (!ensure_hotspot_only(req)) return ESP_FAIL;

    cJSON *body = read_json_body(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    app_config_t old_cfg, cfg;
    app_config_get(&old_cfg);
    cfg = old_cfg;

    cJSON *it;
    if (cJSON_IsNumber(it = cJSON_GetObjectItemCaseSensitive(body, "publish_interval_ms")) && it->valuedouble >= 1000) {
        cfg.publish_interval_ms = (uint32_t)it->valuedouble;
    }
    if (cJSON_IsNumber(it = cJSON_GetObjectItemCaseSensitive(body, "lcd_interval_ms")) && it->valuedouble >= 1000) {
        cfg.lcd_interval_ms = (uint32_t)it->valuedouble;
    }

    it = cJSON_GetObjectItemCaseSensitive(body, "ap_pass");
    if (cJSON_IsString(it) && it->valuestring) {
        if (strlen(it->valuestring) < 8) {
            cJSON_Delete(body);
            cJSON *res = cJSON_CreateObject();
            cJSON_AddBoolToObject(res, "ok", false);
            cJSON_AddStringToObject(res, "error", "Hotspot password must be at least 8 characters (WPA2)");
            return send_json(req, res);
        }
        strlcpy(cfg.ap_pass, it->valuestring, sizeof(cfg.ap_pass));
    }

    copy_json_str(body, "mqtt_host", cfg.mqtt_host, sizeof(cfg.mqtt_host));
    if (cJSON_IsNumber(it = cJSON_GetObjectItemCaseSensitive(body, "mqtt_port")) && it->valueint > 0) {
        cfg.mqtt_port = (uint16_t)it->valueint;
    }
    copy_json_str(body, "mqtt_user", cfg.mqtt_user, sizeof(cfg.mqtt_user));
    copy_json_str(body, "mqtt_pass", cfg.mqtt_pass, sizeof(cfg.mqtt_pass));
    copy_json_str(body, "mqtt_pub_topic", cfg.mqtt_pub_topic, sizeof(cfg.mqtt_pub_topic));
    copy_json_str(body, "mqtt_sub_topic", cfg.mqtt_sub_topic, sizeof(cfg.mqtt_sub_topic));

    cJSON_Delete(body);

    bool mqtt_changed = (strcmp(old_cfg.mqtt_host, cfg.mqtt_host) != 0 ||
                         old_cfg.mqtt_port != cfg.mqtt_port ||
                         strcmp(old_cfg.mqtt_user, cfg.mqtt_user) != 0 ||
                         strcmp(old_cfg.mqtt_pass, cfg.mqtt_pass) != 0 ||
                         strcmp(old_cfg.mqtt_sub_topic, cfg.mqtt_sub_topic) != 0);
    bool ap_pass_changed = (strcmp(old_cfg.ap_pass, cfg.ap_pass) != 0);

    esp_err_t err = app_config_save(&cfg);
    if (mqtt_changed) {
        mqtt_manager_restart();
    }
    if (ap_pass_changed) {
        wifi_manager_update_ap_pass(cfg.ap_pass);
    }

    cJSON *res = cJSON_CreateObject();
    cJSON_AddBoolToObject(res, "ok", err == ESP_OK);
    return send_json(req, res);
}

static esp_err_t handle_wifi_scan(httpd_req_t *req)
{
    if (!ensure_hotspot_only(req)) return ESP_FAIL;

    wifi_scan_entry_t aps[WIFI_MGR_MAX_SCAN_APS];
    uint16_t count = 0;
    esp_err_t err = wifi_manager_scan(aps, WIFI_MGR_MAX_SCAN_APS, &count);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", err == ESP_OK);
    cJSON *arr = cJSON_AddArrayToObject(root, "networks");
    for (uint16_t i = 0; i < count; i++) {
        if (aps[i].ssid[0] == '\0') continue;
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "ssid", aps[i].ssid);
        cJSON_AddNumberToObject(item, "rssi", aps[i].rssi);
        cJSON_AddBoolToObject(item, "auth", aps[i].authmode != 0);
        cJSON_AddItemToArray(arr, item);
    }
    return send_json(req, root);
}

static esp_err_t handle_wifi_connect(httpd_req_t *req)
{
    if (!ensure_hotspot_only(req)) return ESP_FAIL;

    cJSON *body = read_json_body(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *j_ssid = cJSON_GetObjectItemCaseSensitive(body, "ssid");
    cJSON *j_pass = cJSON_GetObjectItemCaseSensitive(body, "pass");
    cJSON *j_rem = cJSON_GetObjectItemCaseSensitive(body, "remember");
    cJSON *j_saved = cJSON_GetObjectItemCaseSensitive(body, "use_saved");

    if (!cJSON_IsString(j_ssid) || j_ssid->valuestring[0] == '\0') {
        cJSON_Delete(body);
        cJSON *res = cJSON_CreateObject();
        cJSON_AddBoolToObject(res, "ok", false);
        cJSON_AddStringToObject(res, "error", "SSID is required");
        return send_json(req, res);
    }

    char pass_buf[APP_WIFI_PASS_MAX] = {0};
    bool remember = cJSON_IsBool(j_rem) ? cJSON_IsTrue(j_rem) : true;

    if (cJSON_IsBool(j_saved) && cJSON_IsTrue(j_saved)) {
        app_config_t cfg;
        app_config_get(&cfg);
        for (int i = 0; i < cfg.saved_count; i++) {
            if (strcmp(cfg.saved_networks[i].ssid, j_ssid->valuestring) == 0) {
                strlcpy(pass_buf, cfg.saved_networks[i].pass, sizeof(pass_buf));
                break;
            }
        }
        remember = true;
    } else if (cJSON_IsString(j_pass) && j_pass->valuestring) {
        strlcpy(pass_buf, j_pass->valuestring, sizeof(pass_buf));
    }

    esp_err_t err = wifi_manager_connect(j_ssid->valuestring, pass_buf, remember);
    cJSON_Delete(body);

    cJSON *res = cJSON_CreateObject();
    cJSON_AddBoolToObject(res, "ok", err == ESP_OK);
    return send_json(req, res);
}

static esp_err_t handle_wifi_forget(httpd_req_t *req)
{
    if (!ensure_hotspot_only(req)) return ESP_FAIL;

    cJSON *body = read_json_body(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    cJSON *j_ssid = cJSON_GetObjectItemCaseSensitive(body, "ssid");
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (cJSON_IsString(j_ssid)) {
        err = app_config_forget_wifi(j_ssid->valuestring);
    }
    cJSON_Delete(body);

    cJSON *res = cJSON_CreateObject();
    cJSON_AddBoolToObject(res, "ok", err == ESP_OK);
    return send_json(req, res);
}

static esp_err_t handle_404_redirect(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    if (!ensure_hotspot_only(req)) return ESP_FAIL;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

esp_err_t web_server_start(void)
{
    if (s_server) {
        return ESP_OK;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 8;
    cfg.lru_purge_enable = true;

    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start HTTP server: %s", esp_err_to_name(err));
        return err;
    }

    static const httpd_uri_t routes[] = {
        {.uri = "/",                .method = HTTP_GET,  .handler = handle_root},
        {.uri = "/api/status",      .method = HTTP_GET,  .handler = handle_status},
        {.uri = "/api/config",      .method = HTTP_GET,  .handler = handle_get_config},
        {.uri = "/api/config",      .method = HTTP_POST, .handler = handle_post_config},
        {.uri = "/api/wifi/scan",   .method = HTTP_GET,  .handler = handle_wifi_scan},
        {.uri = "/api/wifi/connect",.method = HTTP_POST, .handler = handle_wifi_connect},
        {.uri = "/api/wifi/forget", .method = HTTP_POST, .handler = handle_wifi_forget},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_register_uri_handler(s_server, &routes[i]);
    }
    httpd_register_err_handler(s_server, HTTPD_404_NOT_FOUND, handle_404_redirect);

    ESP_LOGI(TAG, "HTTP server started on Hotspot (192.168.4.1:%u)", cfg.server_port);
    return ESP_OK;
}
