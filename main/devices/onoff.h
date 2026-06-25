#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t matter_onoff_set(uint64_t node_id, uint16_t endpoint_id, bool onoff);

#ifdef __cplusplus
}
#endif
