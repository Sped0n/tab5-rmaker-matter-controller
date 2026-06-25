#include "devices/light.h"

#include "model/device_registry.h"
#include "viewmodel/devices_view_model.h"

#include <esp_check.h>
#include <esp_log.h>
#include <esp_matter_controller_cluster_command.h>

#include <app/data-model/Decode.h>
#include <platform/PlatformManager.h>

#include <inttypes.h>
#include <stdlib.h>

static const char *TAG = "matter_light";

static constexpr uint32_t kLevelControlCluster = 0x0008;
static constexpr uint32_t kOnOffCluster = 0x0006;
static constexpr uint32_t kColorControlCluster = 0x0300;
static constexpr uint32_t kOnOffAttribute = 0x0000;
static constexpr uint32_t kCurrentLevelAttribute = 0x0000;
static constexpr uint32_t kCurrentHueAttribute = 0x0000;
static constexpr uint32_t kCurrentSaturationAttribute = 0x0001;
static constexpr uint32_t kColorTemperatureMiredsAttribute = 0x0007;
static constexpr uint32_t kMoveToLevelWithOnOffCommand = 0x0004;
static constexpr uint32_t kMoveToHueAndSaturationCommand = 0x0006;
static constexpr uint32_t kMoveToColorTemperatureCommand = 0x000A;
static constexpr uint16_t kTransitionTime = 0;
static constexpr uint16_t kCctMinKelvin = 2700;
static constexpr uint16_t kCctMaxKelvin = 6500;

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    uint32_t cluster_id;
    uint32_t command_id;
    char payload[80];
} light_command_t;

static uint8_t percent_to_level(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    return (uint8_t)((percent * 254 + 50) / 100);
}

static uint8_t degrees_to_hue(uint16_t degrees)
{
    if (degrees > 360) {
        degrees = 360;
    }
    return (uint8_t)((degrees * 254 + 180) / 360);
}

static void get_cached_hs(uint64_t node_id, uint16_t endpoint_id, uint8_t *hue, uint8_t *saturation)
{
    uint8_t cached_hue = degrees_to_hue(45);
    uint8_t cached_saturation = 254;
    if (matter_device_list_try_lock()) {
        matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
        if (node && node->device_type == MATTER_DEVICE_LIGHT) {
            cached_hue = node->state.light.hue;
            if (node->state.light.saturation > 0) {
                cached_saturation = node->state.light.saturation;
            }
        }
        matter_device_list_unlock();
    }
    if (hue) {
        *hue = cached_hue;
    }
    if (saturation) {
        *saturation = cached_saturation;
    }
}

static uint16_t kelvin_to_mireds(uint16_t kelvin)
{
    if (kelvin < kCctMinKelvin) {
        kelvin = kCctMinKelvin;
    } else if (kelvin > kCctMaxKelvin) {
        kelvin = kCctMaxKelvin;
    }
    return (uint16_t)(1000000UL / kelvin);
}

static void notify_refresh(void)
{
    devices_vm_notify_refresh();
}

void matter_light_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                            chip::TLV::TLVReader *data)
{
    if (!data) {
        return;
    }

    bool changed = false;
    bool found = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node && node->device_type == MATTER_DEVICE_LIGHT) {
        found = true;
        if (!node->is_online) {
            node->is_online = true;
            ++matter_device_list.online_num;
            changed = true;
        }
        if (path.mClusterId == kOnOffCluster && path.mAttributeId == kOnOffAttribute) {
            bool onoff = false;
            CHIP_ERROR err = chip::app::DataModel::Decode(*data, onoff);
            if (err == CHIP_NO_ERROR) {
                if (node->state.light.onoff != onoff) {
                    node->state.light.onoff = onoff;
                    changed = true;
                }
            } else {
                ESP_LOGW(TAG, "Decode OnOff failed: %s", chip::ErrorStr(err));
            }
        } else if (path.mClusterId == kLevelControlCluster && path.mAttributeId == kCurrentLevelAttribute) {
            chip::app::DataModel::Nullable<uint8_t> level;
            CHIP_ERROR err = chip::app::DataModel::Decode(*data, level);
            if (err == CHIP_NO_ERROR && !level.IsNull()) {
                uint8_t value = level.Value();
                if (node->state.light.level != value) {
                    node->state.light.level = value;
                    changed = true;
                }
            } else if (err != CHIP_NO_ERROR) {
                ESP_LOGW(TAG, "Decode CurrentLevel failed: %s", chip::ErrorStr(err));
            }
        } else if (path.mClusterId == kColorControlCluster && path.mAttributeId == kColorTemperatureMiredsAttribute) {
            uint16_t value = 0;
            CHIP_ERROR err = chip::app::DataModel::Decode(*data, value);
            if (err == CHIP_NO_ERROR) {
                if (node->state.light.cct_mireds != value) {
                    node->state.light.cct_mireds = value;
                    changed = true;
                }
            } else {
                ESP_LOGW(TAG, "Decode ColorTemperatureMireds failed: %s", chip::ErrorStr(err));
            }
        } else if (path.mClusterId == kColorControlCluster && path.mAttributeId == kCurrentHueAttribute) {
            uint8_t value = 0;
            CHIP_ERROR err = chip::app::DataModel::Decode(*data, value);
            if (err == CHIP_NO_ERROR) {
                if (node->state.light.hue != value) {
                    node->state.light.hue = value;
                    changed = true;
                }
            } else {
                ESP_LOGW(TAG, "Decode CurrentHue failed: %s", chip::ErrorStr(err));
            }
        } else if (path.mClusterId == kColorControlCluster && path.mAttributeId == kCurrentSaturationAttribute) {
            uint8_t value = 0;
            CHIP_ERROR err = chip::app::DataModel::Decode(*data, value);
            if (err == CHIP_NO_ERROR) {
                if (node->state.light.saturation != value) {
                    node->state.light.saturation = value;
                    changed = true;
                }
            } else {
                ESP_LOGW(TAG, "Decode CurrentSaturation failed: %s", chip::ErrorStr(err));
            }
        }
    }
    matter_device_list_unlock();
    if (!found) {
        ESP_LOGW(TAG, "Light report for unknown endpoint node=0x%" PRIx64 " endpoint=%u cluster=0x%04" PRIx32
                      " attribute=0x%04" PRIx32,
                 remote_node_id, path.mEndpointId, path.mClusterId, path.mAttributeId);
    }
    if (changed) {
        notify_refresh();
    }
}

static void command_work(intptr_t arg)
{
    light_command_t *action = (light_command_t *)arg;
    if (!action) {
        return;
    }
    auto on_success = [](void *, const chip::app::ConcreteCommandPath &, const chip::app::StatusIB &status,
                         chip::TLV::TLVReader *) {
        if (!status.IsSuccess()) {
            ESP_LOGW(TAG, "Light command returned failure");
        }
    };
    auto on_error = [](void *, CHIP_ERROR error) { ESP_LOGW(TAG, "Light command failed: %s", chip::ErrorStr(error)); };
    auto *cmd = chip::Platform::New<esp_matter::controller::cluster_command>(
        action->node_id, action->endpoint_id, action->cluster_id, action->command_id, action->payload,
        chip::NullOptional, on_success, on_error);
    if (cmd) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(cmd->send_command());
        notify_refresh();
    }
    free(action);
}

static esp_err_t schedule_command(light_command_t *arg)
{
    ESP_RETURN_ON_FALSE(arg, ESP_ERR_NO_MEM, TAG, "alloc command failed");
    CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(command_work, (intptr_t)arg);
    if (err != CHIP_NO_ERROR) {
        free(arg);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void update_cache(uint64_t node_id, uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                         uint16_t value)
{
    if (!matter_device_list_try_lock()) {
        return;
    }
    matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
    if (node && node->device_type == MATTER_DEVICE_LIGHT) {
        if (cluster_id == kLevelControlCluster && attribute_id == kCurrentLevelAttribute) {
            node->state.light.level = (uint8_t)value;
        } else if (cluster_id == kColorControlCluster && attribute_id == kColorTemperatureMiredsAttribute) {
            node->state.light.cct_mireds = value;
        } else if (cluster_id == kColorControlCluster && attribute_id == kCurrentHueAttribute) {
            node->state.light.hue = (uint8_t)value;
        } else if (cluster_id == kColorControlCluster && attribute_id == kCurrentSaturationAttribute) {
            node->state.light.saturation = (uint8_t)value;
        }
    }
    matter_device_list_unlock();
}

esp_err_t matter_light_set_brightness(uint64_t node_id, uint16_t endpoint_id, uint8_t percent)
{
    const uint8_t level = percent_to_level(percent);
    light_command_t *arg = (light_command_t *)calloc(1, sizeof(light_command_t));
    ESP_RETURN_ON_FALSE(arg, ESP_ERR_NO_MEM, TAG, "alloc brightness command failed");
    arg->node_id = node_id;
    arg->endpoint_id = endpoint_id;
    arg->cluster_id = kLevelControlCluster;
    arg->command_id = kMoveToLevelWithOnOffCommand;
    snprintf(arg->payload, sizeof(arg->payload),
             "{\"0:U8\": %u, \"1:U16\": %u, \"2:U8\": 0, \"3:U8\": 0}", level, kTransitionTime);
    update_cache(node_id, endpoint_id, kLevelControlCluster, kCurrentLevelAttribute, level);
    return schedule_command(arg);
}

esp_err_t matter_light_set_cct_kelvin(uint64_t node_id, uint16_t endpoint_id, uint16_t kelvin)
{
    const uint16_t mireds = kelvin_to_mireds(kelvin);
    light_command_t *arg = (light_command_t *)calloc(1, sizeof(light_command_t));
    ESP_RETURN_ON_FALSE(arg, ESP_ERR_NO_MEM, TAG, "alloc cct command failed");
    arg->node_id = node_id;
    arg->endpoint_id = endpoint_id;
    arg->cluster_id = kColorControlCluster;
    arg->command_id = kMoveToColorTemperatureCommand;
    snprintf(arg->payload, sizeof(arg->payload),
             "{\"0:U16\": %u, \"1:U16\": %u, \"2:U8\": 0, \"3:U8\": 0}", mireds, kTransitionTime);
    update_cache(node_id, endpoint_id, kColorControlCluster, kColorTemperatureMiredsAttribute, mireds);
    return schedule_command(arg);
}

esp_err_t matter_light_set_hue_degrees(uint64_t node_id, uint16_t endpoint_id, uint16_t degrees)
{
    const uint8_t hue = degrees_to_hue(degrees);
    uint8_t saturation = 254;
    get_cached_hs(node_id, endpoint_id, NULL, &saturation);
    light_command_t *arg = (light_command_t *)calloc(1, sizeof(light_command_t));
    ESP_RETURN_ON_FALSE(arg, ESP_ERR_NO_MEM, TAG, "alloc hue command failed");
    arg->node_id = node_id;
    arg->endpoint_id = endpoint_id;
    arg->cluster_id = kColorControlCluster;
    arg->command_id = kMoveToHueAndSaturationCommand;
    snprintf(arg->payload, sizeof(arg->payload),
             "{\"0:U8\": %u, \"1:U8\": %u, \"2:U16\": %u, \"3:U8\": 0, \"4:U8\": 0}", hue,
             saturation, kTransitionTime);
    update_cache(node_id, endpoint_id, kColorControlCluster, kCurrentHueAttribute, hue);
    update_cache(node_id, endpoint_id, kColorControlCluster, kCurrentSaturationAttribute, saturation);
    return schedule_command(arg);
}

esp_err_t matter_light_set_saturation(uint64_t node_id, uint16_t endpoint_id, uint8_t percent)
{
    const uint8_t saturation = percent_to_level(percent);
    uint8_t hue = degrees_to_hue(45);
    get_cached_hs(node_id, endpoint_id, &hue, NULL);
    light_command_t *arg = (light_command_t *)calloc(1, sizeof(light_command_t));
    ESP_RETURN_ON_FALSE(arg, ESP_ERR_NO_MEM, TAG, "alloc saturation command failed");
    arg->node_id = node_id;
    arg->endpoint_id = endpoint_id;
    arg->cluster_id = kColorControlCluster;
    arg->command_id = kMoveToHueAndSaturationCommand;
    snprintf(arg->payload, sizeof(arg->payload),
             "{\"0:U8\": %u, \"1:U8\": %u, \"2:U16\": %u, \"3:U8\": 0, \"4:U8\": 0}", hue,
             saturation, kTransitionTime);
    update_cache(node_id, endpoint_id, kColorControlCluster, kCurrentHueAttribute, hue);
    update_cache(node_id, endpoint_id, kColorControlCluster, kCurrentSaturationAttribute, saturation);
    return schedule_command(arg);
}
