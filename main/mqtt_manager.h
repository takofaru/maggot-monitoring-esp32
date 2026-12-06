#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t mqtt_manager_start(void);
esp_err_t mqtt_manager_restart(void);
bool mqtt_manager_is_connected(void);
bool mqtt_manager_publish_sensor(float temp, float hum, const char *phase, uint32_t age_days);

#ifdef __cplusplus
}
#endif
