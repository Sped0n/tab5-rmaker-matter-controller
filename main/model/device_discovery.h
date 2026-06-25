#pragma once

#include "model/device_registry.h"

#include <app_rmaker_matter_device_list.h>
#include <esp_err.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t matter_device_discovery_rebuild(matter_device_t *dev_list, bool prune_removed);
bool matter_device_discovery_is_running(void);
bool matter_device_discovery_is_running_locked(void);

#ifdef __cplusplus
}
#endif
