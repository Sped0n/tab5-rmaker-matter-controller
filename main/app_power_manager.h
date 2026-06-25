#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool present;
    bool charging;
    uint8_t percent;
} app_power_manager_data_t;

esp_err_t app_power_manager_start(void);
esp_err_t app_power_manager_read_battery(app_power_manager_data_t *out);
void app_power_manager_shutdown(const char *reason);

#ifdef __cplusplus
}
#endif
