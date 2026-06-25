#include "model/device_types.h"

static constexpr uint32_t kDeviceOnOffLight = 0x0100;
static constexpr uint32_t kDeviceOnOffSwitch = 0x0103;
static constexpr uint32_t kDeviceOnOffLightV2 = 0x010D;
static constexpr uint32_t kDeviceDoorLock = 0x000A;
static constexpr uint32_t kDeviceLightSensor = 0x0106;
static constexpr uint32_t kDeviceOccupancySensor = 0x0107;
static constexpr uint32_t kDeviceTemperatureSensor = 0x0302;
static constexpr uint32_t kDeviceHumiditySensor = 0x0307;
static constexpr uint32_t kDeviceRoboticVacuumCleaner = 0x0074;
static constexpr uint32_t kClusterTemperatureMeasurement = 0x0402;
static constexpr uint32_t kClusterIlluminanceMeasurement = 0x0400;
static constexpr uint32_t kClusterRelativeHumidityMeasurement = 0x0405;
static constexpr uint32_t kClusterOccupancySensing = 0x0406;

matter_device_type_t matter_device_type_from_spec_id(uint32_t device_type_id)
{
    switch (device_type_id) {
    case kDeviceOnOffLight:
    case kDeviceOnOffLightV2:
        return MATTER_DEVICE_LIGHT;
    case kDeviceOnOffSwitch:
        return MATTER_DEVICE_SWITCH;
    case kDeviceDoorLock:
        return MATTER_DEVICE_DOOR_LOCK;
    case kDeviceRoboticVacuumCleaner:
        return MATTER_DEVICE_RVC;
    case kDeviceLightSensor:
    case kDeviceTemperatureSensor:
    case kDeviceHumiditySensor:
    case kDeviceOccupancySensor:
        return MATTER_DEVICE_SENSOR;
    default:
        return MATTER_DEVICE_UNKNOWN;
    }
}

matter_sensor_kind_t matter_sensor_kind_from_device_type_id(uint32_t device_type_id)
{
    switch (device_type_id) {
    case kDeviceTemperatureSensor:
        return MATTER_SENSOR_KIND_TEMPERATURE;
    case kDeviceHumiditySensor:
        return MATTER_SENSOR_KIND_HUMIDITY;
    case kDeviceOccupancySensor:
        return MATTER_SENSOR_KIND_OCCUPANCY;
    case kDeviceLightSensor:
        return MATTER_SENSOR_KIND_ILLUMINANCE;
    default:
        return MATTER_SENSOR_KIND_UNKNOWN;
    }
}

matter_sensor_kind_t matter_sensor_kind_from_cluster(uint32_t cluster_id)
{
    switch (cluster_id) {
    case kClusterTemperatureMeasurement:
        return MATTER_SENSOR_KIND_TEMPERATURE;
    case kClusterRelativeHumidityMeasurement:
        return MATTER_SENSOR_KIND_HUMIDITY;
    case kClusterOccupancySensing:
        return MATTER_SENSOR_KIND_OCCUPANCY;
    case kClusterIlluminanceMeasurement:
        return MATTER_SENSOR_KIND_ILLUMINANCE;
    default:
        return MATTER_SENSOR_KIND_UNKNOWN;
    }
}
