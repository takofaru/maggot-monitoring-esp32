#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#include "app_config.h"
#include "dht11.h"
#include "lcd_i2c.h"
#include "wifi_manager.h"
#include "mqtt_manager.h"
#include "web_server.h"

static const char *TAG = "maggot_main";

#define DHT_PIN         GPIO_NUM_32
#define LED_HIJAU_PIN   GPIO_NUM_25
#define LED_KUNING_PIN  GPIO_NUM_26
#define BUZZER_PIN      GPIO_NUM_27
#define I2C_SDA_PIN     GPIO_NUM_21
#define I2C_SCL_PIN     GPIO_NUM_22
#define LCD_I2C_ADDR    0x27

#define ONE_DAY_MS      86400000ULL

static esp_timer_handle_t s_buzzer_timer = NULL;

static void buzzer_off_cb(void *arg)
{
    (void)arg;
    gpio_set_level(BUZZER_PIN, 0);
}

static void buzzer_pulse_300ms(void)
{
    gpio_set_level(BUZZER_PIN, 1);
    if (s_buzzer_timer) {
        esp_timer_stop(s_buzzer_timer);
        esp_timer_start_once(s_buzzer_timer, 300000ULL);
    }
}

static void init_gpio(void)
{
    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << LED_HIJAU_PIN) | (1ULL << LED_KUNING_PIN) | (1ULL << BUZZER_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&out_cfg));
    gpio_set_level(LED_HIJAU_PIN, 0);
    gpio_set_level(LED_KUNING_PIN, 0);
    gpio_set_level(BUZZER_PIN, 0);

    esp_timer_create_args_t t_args = {
        .callback = buzzer_off_cb,
        .name = "buzzer_off",
    };
    ESP_ERROR_CHECK(esp_timer_create(&t_args, &s_buzzer_timer));
}

static void update_lcd_page(int *page, const app_runtime_state_t *rt)
{
    char line[17];
    if (!rt->sensor_ok) {
        lcd_i2c_center(0, "DHT11 ERROR");
        lcd_i2c_center(1, "CEK SENSOR");
        return;
    }

    switch (*page) {
    case 0:
        lcd_i2c_center(0, "SUHU");
        snprintf(line, sizeof(line), "%.1f C", rt->temperature);
        lcd_i2c_center(1, line);
        break;
    case 1:
        lcd_i2c_center(0, "KELEMBAPAN");
        snprintf(line, sizeof(line), "%.0f %%", rt->humidity);
        lcd_i2c_center(1, line);
        break;
    default:
        lcd_i2c_center(0, "STATUS");
        lcd_i2c_center(1, rt->normal ? "NORMAL" : "WARNING!");
        break;
    }
    *page = (*page + 1) % 3;
}

static void sensor_monitor_task(void *arg)
{
    (void)arg;
    app_config_t *cfg = malloc(sizeof(app_config_t));
    if (!cfg) {
        ESP_LOGE(TAG, "Failed to allocate app_config_t in sensor_monitor_task");
        vTaskDelete(NULL);
        return;
    }

    int64_t last_pub_ms = -100000;
    int64_t last_lcd_ms = -100000;
    int lcd_page = 0;
    bool mqtt_started = false;
    int64_t boot_ip_until_ms = (esp_timer_get_time() / 1000LL) + 20000;
    lcd_i2c_center(0, "HOTSPOT IP");
    lcd_i2c_center(1, "192.168.4.1");

    app_runtime_state_t rt = {0};

    while (1) {
        int64_t now_ms = esp_timer_get_time() / 1000LL;
        app_config_get(cfg);

        wifi_mgr_status_t w;
        wifi_manager_get_status(&w);
        if (w.sta_connected && !mqtt_started) {
            if (mqtt_manager_start() == ESP_OK) {
                mqtt_started = true;
            }
        }

        if ((now_ms - last_pub_ms) >= (int64_t)cfg->publish_interval_ms) {
            last_pub_ms = now_ms;

            float temp = 0.0f, hum = 0.0f;
            esp_err_t derr = dht11_read(DHT_PIN, &temp, &hum);

            uint32_t age_days = cfg->age_offset_days + (uint32_t)((uint64_t)now_ms / ONE_DAY_MS);
            if (!cfg->phase_override) {
                const char *auto_phase = app_phase_for_age(age_days);
                strlcpy(rt.phase, auto_phase, sizeof(rt.phase));
                app_phase_defaults(auto_phase, &rt.temp_min, &rt.temp_max, &rt.humid_min, &rt.humid_max);
            } else {
                strlcpy(rt.phase, cfg->phase_name, sizeof(rt.phase));
                rt.temp_min = cfg->temp_min;
                rt.temp_max = cfg->temp_max;
                rt.humid_min = cfg->humid_min;
                rt.humid_max = cfg->humid_max;
            }
            rt.age_days = age_days;

            if (derr != ESP_OK) {
                rt.sensor_ok = false;
                rt.normal = false;
                gpio_set_level(LED_HIJAU_PIN, 0);
                gpio_set_level(LED_KUNING_PIN, 1);
                buzzer_pulse_300ms();
                ESP_LOGW(TAG, "DHT11 read error: %s (MQTT publish skipped)", esp_err_to_name(derr));
            } else {
                rt.sensor_ok = true;
                rt.temperature = temp;
                rt.humidity = hum;
                rt.normal = (temp >= rt.temp_min && temp <= rt.temp_max &&
                             hum >= rt.humid_min && hum <= rt.humid_max);

                if (rt.normal) {
                    gpio_set_level(LED_HIJAU_PIN, 1);
                    gpio_set_level(LED_KUNING_PIN, 0);
                    gpio_set_level(BUZZER_PIN, 0);
                } else {
                    gpio_set_level(LED_HIJAU_PIN, 0);
                    gpio_set_level(LED_KUNING_PIN, 1);
                    buzzer_pulse_300ms();
                }

                if (w.sta_connected) {
                    mqtt_manager_publish_sensor(temp, hum, rt.phase, age_days);
                }

                ESP_LOGI(TAG, "Age=%lud Phase=%s T=%.1fC H=%.1f%% [%s]",
                         (unsigned long)age_days, rt.phase, temp, hum,
                         rt.normal ? "NORMAL" : "WARNING!");
            }
            app_runtime_set(&rt);
        }

        if (now_ms >= boot_ip_until_ms && (now_ms - last_lcd_ms) >= (int64_t)cfg->lcd_interval_ms) {
            last_lcd_ms = now_ms;
            update_lcd_page(&lcd_page, &rt);
        }

        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    app_config_init();
    init_gpio();
    dht11_init(DHT_PIN);
    lcd_i2c_init(I2C_SDA_PIN, I2C_SCL_PIN, LCD_I2C_ADDR);

    lcd_i2c_center(0, "SMART MAGGOT");
    lcd_i2c_center(1, "MONITORING");
    vTaskDelay(pdMS_TO_TICKS(1500));

    ESP_ERROR_CHECK(wifi_manager_init());
    ESP_ERROR_CHECK(web_server_start());

    xTaskCreate(sensor_monitor_task, "sensor_mon", 8192, NULL, 5, NULL);
}
