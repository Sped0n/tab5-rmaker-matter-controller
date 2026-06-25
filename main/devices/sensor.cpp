#include "model/device_registry.h"
#include "viewmodel/devices_view_model.h"

#include <esp_err.h>
#include <esp_timer.h>

#include <app/data-model/Decode.h>

static constexpr uint32_t kTemperatureCluster = 0x0402;
static constexpr uint32_t kIlluminanceCluster = 0x0400;
static constexpr uint32_t kHumidityCluster = 0x0405;
static constexpr uint32_t kOccupancyCluster = 0x0406;
static constexpr uint32_t kMeasuredValueAttribute = 0x0000;
static constexpr uint32_t kOccupancyAttribute = 0x0000;

static matter_sensor_kind_t sensor_kind_for_path(const chip::app::ConcreteDataAttributePath &path)
{
    if (path.mAttributeId != kMeasuredValueAttribute && path.mAttributeId != kOccupancyAttribute) {
        return MATTER_SENSOR_KIND_UNKNOWN;
    }
    switch (path.mClusterId) {
    case kTemperatureCluster:
        return path.mAttributeId == kMeasuredValueAttribute ? MATTER_SENSOR_KIND_TEMPERATURE
                                                            : MATTER_SENSOR_KIND_UNKNOWN;
    case kHumidityCluster:
        return path.mAttributeId == kMeasuredValueAttribute ? MATTER_SENSOR_KIND_HUMIDITY
                                                            : MATTER_SENSOR_KIND_UNKNOWN;
    case kOccupancyCluster:
        return path.mAttributeId == kOccupancyAttribute ? MATTER_SENSOR_KIND_OCCUPANCY
                                                        : MATTER_SENSOR_KIND_UNKNOWN;
    case kIlluminanceCluster:
        return path.mAttributeId == kMeasuredValueAttribute ? MATTER_SENSOR_KIND_ILLUMINANCE
                                                            : MATTER_SENSOR_KIND_UNKNOWN;
    default:
        return MATTER_SENSOR_KIND_UNKNOWN;
    }
}

static bool decode_sensor_value(matter_sensor_kind_t kind, chip::TLV::TLVReader *data, int32_t *value, bool *valid)
{
    if (!data || !value || !valid) {
        return false;
    }
    *valid = true;
    switch (kind) {
    case MATTER_SENSOR_KIND_TEMPERATURE: {
        chip::app::DataModel::Nullable<int16_t> decoded;
        if (chip::app::DataModel::Decode(*data, decoded) != CHIP_NO_ERROR) {
            return false;
        }
        if (decoded.IsNull()) {
            *valid = false;
            return true;
        }
        *value = decoded.Value();
        return true;
    }
    case MATTER_SENSOR_KIND_HUMIDITY: {
        chip::app::DataModel::Nullable<uint16_t> decoded;
        if (chip::app::DataModel::Decode(*data, decoded) != CHIP_NO_ERROR) {
            return false;
        }
        if (decoded.IsNull()) {
            *valid = false;
            return true;
        }
        *value = decoded.Value();
        return true;
    }
    case MATTER_SENSOR_KIND_OCCUPANCY: {
        uint8_t decoded = 0;
        if (chip::app::DataModel::Decode(*data, decoded) != CHIP_NO_ERROR) {
            return false;
        }
        *value = decoded & 0x01;
        return true;
    }
    case MATTER_SENSOR_KIND_ILLUMINANCE: {
        chip::app::DataModel::Nullable<uint16_t> decoded;
        if (chip::app::DataModel::Decode(*data, decoded) != CHIP_NO_ERROR) {
            return false;
        }
        if (decoded.IsNull()) {
            *valid = false;
            return true;
        }
        *value = decoded.Value();
        return true;
    }
    default:
        return false;
    }
}

void matter_sensor_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                             chip::TLV::TLVReader *data)
{
    matter_sensor_kind_t kind = sensor_kind_for_path(path);
    int32_t value = 0;
    bool valid = true;
    if (kind == MATTER_SENSOR_KIND_UNKNOWN || !decode_sensor_value(kind, data, &value, &valid)) {
        return;
    }

    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node && node->device_type == MATTER_DEVICE_SENSOR && kind < MATTER_SENSOR_KIND_COUNT) {
        matter_sensor_state_t *sensor = &node->state.sensor;
        if (matter_sensor_present(sensor, kind) && matter_sensor_endpoint(sensor, kind) == path.mEndpointId) {
            if (!node->is_online) {
                node->is_online = true;
                ++matter_device_list.online_num;
                changed = true;
            }
            if (!valid) {
                if (matter_sensor_online(sensor, kind)) {
                    matter_sensor_set_online(sensor, kind, false);
                    matter_sensor_mark_changed(sensor, kind, esp_timer_get_time() / 1000);
                    changed = true;
                }
            } else if (!matter_sensor_online(sensor, kind) || matter_sensor_value(sensor, kind) != value) {
                matter_sensor_set_value(sensor, kind, value);
                matter_sensor_set_online(sensor, kind, true);
                matter_sensor_mark_changed(sensor, kind, esp_timer_get_time() / 1000);
                changed = true;
            }
        }
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}
