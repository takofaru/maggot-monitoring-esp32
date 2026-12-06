#pragma once

#include "driver/gpio.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t dht11_init(gpio_num_t pin);
esp_err_t dht11_read(gpio_num_t pin, float *temperature, float *humidity);

#ifdef __cplusplus
}
#endif
