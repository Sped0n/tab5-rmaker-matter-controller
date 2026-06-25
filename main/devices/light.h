#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t matter_light_set_brightness(uint64_t node_id, uint16_t endpoint_id, uint8_t percent);
esp_err_t matter_light_set_cct_kelvin(uint64_t node_id, uint16_t endpoint_id, uint16_t kelvin);
esp_err_t matter_light_set_hue_degrees(uint64_t node_id, uint16_t endpoint_id, uint16_t degrees);
esp_err_t matter_light_set_saturation(uint64_t node_id, uint16_t endpoint_id, uint8_t percent);

#ifdef __cplusplus
}
#endif
