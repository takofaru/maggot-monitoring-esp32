#pragma once

#include <stdint.h>
#include "driver/gpio.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t lcd_i2c_init(gpio_num_t sda, gpio_num_t scl, uint8_t addr);
void lcd_i2c_clear(void);
void lcd_i2c_center(int row, const char *text);

#ifdef __cplusplus
}
#endif
