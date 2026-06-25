#pragma once

#include "model/device_registry.h"

#ifdef __cplusplus
extern "C" {
#endif

matter_device_type_t matter_device_type_from_spec_id(uint32_t device_type_id);
matter_sensor_kind_t matter_sensor_kind_from_device_type_id(uint32_t device_type_id);
matter_sensor_kind_t matter_sensor_kind_from_cluster(uint32_t cluster_id);

#ifdef __cplusplus
}
#endif
