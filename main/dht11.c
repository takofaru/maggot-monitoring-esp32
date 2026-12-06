#include "dht11.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

static portMUX_TYPE s_dht_mux = portMUX_INITIALIZER_UNLOCKED;

static int wait_for_level(gpio_num_t pin, int level, int timeout_us)
{
    int64_t start = esp_timer_get_time();
    while (gpio_get_level(pin) != level) {
        if ((esp_timer_get_time() - start) > timeout_us) {
            return -1;
        }
    }
    return (int)(esp_timer_get_time() - start);
}

esp_err_t dht11_init(gpio_num_t pin)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << pin),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io_conf);
    if (err == ESP_OK) {
        gpio_set_level(pin, 1);
    }
    return err;
}

esp_err_t dht11_read(gpio_num_t pin, float *temperature, float *humidity)
{
    uint8_t data[5] = {0};

    // Host start signal: pull low for >= 18ms
    gpio_set_level(pin, 0);
    vTaskDelay(pdMS_TO_TICKS(20));

    portENTER_CRITICAL(&s_dht_mux);

    // Release bus (open-drain high via pull-up) and wait 20-40us
    gpio_set_level(pin, 1);
    esp_rom_delay_us(30);

    // Sensor response: ~80us low, ~80us high
    if (wait_for_level(pin, 0, 100) < 0 ||
        wait_for_level(pin, 1, 120) < 0 ||
        wait_for_level(pin, 0, 120) < 0) {
        portEXIT_CRITICAL(&s_dht_mux);
        return ESP_ERR_TIMEOUT;
    }

    // Read 40 bits (5 bytes)
    for (int i = 0; i < 40; i++) {
        if (wait_for_level(pin, 1, 80) < 0) {
            portEXIT_CRITICAL(&s_dht_mux);
            return ESP_ERR_TIMEOUT;
        }
        int high_us = wait_for_level(pin, 0, 110);
        if (high_us < 0) {
            portEXIT_CRITICAL(&s_dht_mux);
            return ESP_ERR_TIMEOUT;
        }
        data[i / 8] <<= 1;
        if (high_us > 40) {
            data[i / 8] |= 1;
        }
    }

    portEXIT_CRITICAL(&s_dht_mux);

    uint8_t checksum = (uint8_t)(data[0] + data[1] + data[2] + data[3]);
    if (data[4] != checksum) {
        return ESP_ERR_INVALID_CRC;
    }

    if (humidity) {
        *humidity = (float)data[0] + (float)data[1] * 0.1f;
    }
    if (temperature) {
        float t = (float)data[2] + (float)(data[3] & 0x7F) * 0.1f;
        if (data[3] & 0x80) {
            t = -t;
        }
        *temperature = t;
    }
    return ESP_OK;
}
