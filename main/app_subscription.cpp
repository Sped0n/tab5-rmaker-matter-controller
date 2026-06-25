#include "app_subscription.h"

#include "model/device_registry.h"
#include "viewmodel/devices_view_model.h"

#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_matter_controller_subscribe_command.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lib/core/CHIPConfig.h>
#include <platform/PlatformManager.h>
#include <sdkconfig.h>

#include <inttypes.h>
#include <stdlib.h>
#include <utility>

static const char *TAG = "matter_subscribe";

using chip::Platform::ScopedMemoryBufferWithSize;
using chip::app::AttributePathParams;

static constexpr uint32_t kOnOffCluster = 0x0006;
static constexpr uint32_t kLevelControlCluster = 0x0008;
static constexpr uint32_t kDoorLockCluster = 0x0101;
static constexpr uint32_t kColorControlCluster = 0x0300;
static constexpr uint32_t kIlluminanceCluster = 0x0400;
static constexpr uint32_t kTemperatureCluster = 0x0402;
static constexpr uint32_t kHumidityCluster = 0x0405;
static constexpr uint32_t kOccupancyCluster = 0x0406;
static constexpr uint32_t kRvcRunModeCluster = 0x0054;
static constexpr uint32_t kRvcCleanModeCluster = 0x0055;
static constexpr uint32_t kRvcOperationalStateCluster = 0x0061;
static constexpr uint32_t kOnOffAttribute = 0x0000;
static constexpr uint32_t kCurrentLevelAttribute = 0x0000;
static constexpr uint32_t kCurrentHueAttribute = 0x0000;
static constexpr uint32_t kCurrentSaturationAttribute = 0x0001;
static constexpr uint32_t kColorTemperatureMiredsAttribute = 0x0007;
static constexpr uint32_t kLockStateAttribute = 0x0000;
static constexpr uint32_t kMeasuredValueAttribute = 0x0000;
static constexpr uint32_t kOccupancyAttribute = 0x0000;
static constexpr uint32_t kSupportedModesAttribute = 0x0000;
static constexpr uint32_t kCurrentModeAttribute = 0x0001;
static constexpr uint32_t kOperationalStateListAttribute = 0x0003;
static constexpr uint32_t kOperationalStateAttribute = 0x0004;
static constexpr uint32_t kSubscribeStaggerMs = 150;
static constexpr uint8_t kMaxPathsPerNode = 32;
static constexpr uint8_t kMaxEndpointsPerNode = 16;
static constexpr size_t kMatterSubscribeMaxNodes = CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES < CONFIG_MAX_EXCHANGE_CONTEXTS
                                                       ? CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES
                                                       : CONFIG_MAX_EXCHANGE_CONTEXTS;

typedef struct {
    uint16_t endpoint_id;
    uint32_t cluster_id;
    uint32_t attribute_id;
} subscribe_path_t;

typedef struct {
    uint64_t node_id;
    uint32_t generation;
    bool keep_subscription;
    uint8_t path_count;
    subscribe_path_t paths[kMaxPathsPerNode];
    uint8_t endpoint_count;
    uint16_t endpoint_ids[kMaxEndpointsPerNode];
} subscribe_target_t;

static uint32_t s_generation;

void matter_light_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                            chip::TLV::TLVReader *data);
void matter_onoff_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                            chip::TLV::TLVReader *data);
void matter_doorlock_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                               chip::TLV::TLVReader *data);
void matter_rvc_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                          chip::TLV::TLVReader *data);
void matter_sensor_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                             chip::TLV::TLVReader *data);

static bool append_endpoint(subscribe_target_t *target, uint16_t endpoint_id)
{
    for (uint8_t i = 0; i < target->endpoint_count; ++i) {
        if (target->endpoint_ids[i] == endpoint_id) {
            return true;
        }
    }
    if (target->endpoint_count >= kMaxEndpointsPerNode) {
        ESP_LOGW(TAG, "Too many subscription endpoints for node=0x%" PRIx64, target->node_id);
        return false;
    }
    target->endpoint_ids[target->endpoint_count++] = endpoint_id;
    return true;
}

static bool append_path(subscribe_target_t *target, uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id)
{
    for (uint8_t i = 0; i < target->path_count; ++i) {
        const subscribe_path_t *path = &target->paths[i];
        if (path->endpoint_id == endpoint_id && path->cluster_id == cluster_id && path->attribute_id == attribute_id) {
            return true;
        }
    }
    if (target->path_count >= kMaxPathsPerNode) {
        ESP_LOGW(TAG, "Too many subscription paths for node=0x%" PRIx64, target->node_id);
        return false;
    }
    target->paths[target->path_count++] = {endpoint_id, cluster_id, attribute_id};
    append_endpoint(target, endpoint_id);
    return true;
}

static subscribe_target_t *target_for_node(subscribe_target_t *targets, size_t *target_count, uint64_t node_id,
                                           uint32_t generation)
{
    for (size_t i = 0; i < *target_count; ++i) {
        if (targets[i].node_id == node_id) {
            return &targets[i];
        }
    }
    if (*target_count >= kMatterSubscribeMaxNodes) {
        ESP_LOGW(TAG, "Too many nodes for subscription refresh");
        return NULL;
    }
    subscribe_target_t *target = &targets[(*target_count)++];
    target->node_id = node_id;
    target->generation = generation;
    target->keep_subscription = true;
    return target;
}

static uint32_t sensor_cluster_for_kind(matter_sensor_kind_t kind)
{
    switch (kind) {
    case MATTER_SENSOR_KIND_TEMPERATURE:
        return kTemperatureCluster;
    case MATTER_SENSOR_KIND_HUMIDITY:
        return kHumidityCluster;
    case MATTER_SENSOR_KIND_OCCUPANCY:
        return kOccupancyCluster;
    case MATTER_SENSOR_KIND_ILLUMINANCE:
        return kIlluminanceCluster;
    default:
        return 0;
    }
}

static uint32_t sensor_attribute_for_kind(matter_sensor_kind_t kind)
{
    return kind == MATTER_SENSOR_KIND_OCCUPANCY ? kOccupancyAttribute : kMeasuredValueAttribute;
}

static void append_device_paths(subscribe_target_t *target, const matter_device_list_node_t *node)
{
    switch (node->device_type) {
    case MATTER_DEVICE_LIGHT:
        append_path(target, node->endpoint_id, kOnOffCluster, kOnOffAttribute);
        append_path(target, node->endpoint_id, kLevelControlCluster, kCurrentLevelAttribute);
        append_path(target, node->endpoint_id, kColorControlCluster, kColorTemperatureMiredsAttribute);
        append_path(target, node->endpoint_id, kColorControlCluster, kCurrentHueAttribute);
        append_path(target, node->endpoint_id, kColorControlCluster, kCurrentSaturationAttribute);
        break;
    case MATTER_DEVICE_SWITCH:
        append_path(target, node->endpoint_id, kOnOffCluster, kOnOffAttribute);
        break;
    case MATTER_DEVICE_DOOR_LOCK:
        append_path(target, node->endpoint_id, kDoorLockCluster, kLockStateAttribute);
        break;
    case MATTER_DEVICE_RVC:
        append_path(target, node->endpoint_id, kRvcRunModeCluster, kSupportedModesAttribute);
        append_path(target, node->endpoint_id, kRvcRunModeCluster, kCurrentModeAttribute);
        append_path(target, node->endpoint_id, kRvcCleanModeCluster, kSupportedModesAttribute);
        append_path(target, node->endpoint_id, kRvcCleanModeCluster, kCurrentModeAttribute);
        append_path(target, node->endpoint_id, kRvcOperationalStateCluster, kOperationalStateListAttribute);
        append_path(target, node->endpoint_id, kRvcOperationalStateCluster, kOperationalStateAttribute);
        break;
    case MATTER_DEVICE_SENSOR:
        for (size_t i = 0; i < MATTER_SENSOR_KIND_COUNT; ++i) {
            const matter_sensor_kind_t kind = (matter_sensor_kind_t)i;
            const uint32_t cluster_id = sensor_cluster_for_kind(kind);
            if (!matter_sensor_present(&node->state.sensor, kind) || cluster_id == 0) {
                continue;
            }
            append_path(target, matter_sensor_endpoint(&node->state.sensor, kind), cluster_id,
                        sensor_attribute_for_kind(kind));
        }
        break;
    default:
        break;
    }
}

static bool mark_sensor_node_offline_locked(matter_device_list_node_t *node)
{
    bool changed = false;
    if (node->is_online) {
        node->is_online = false;
        if (matter_device_list.online_num > 0) {
            --matter_device_list.online_num;
        }
        changed = true;
    }
    for (size_t i = 0; i < MATTER_SENSOR_KIND_COUNT; ++i) {
        const matter_sensor_kind_t kind = (matter_sensor_kind_t)i;
        if (matter_sensor_online(&node->state.sensor, kind)) {
            matter_sensor_set_online(&node->state.sensor, kind, false);
            changed = true;
        }
    }
    return changed;
}

static void mark_endpoint_online(uint64_t node_id, uint16_t endpoint_id, bool online, uint32_t generation)
{
    if (generation != s_generation) {
        return;
    }
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
    if (node) {
        if (online) {
            if (!node->is_online) {
                node->is_online = true;
                ++matter_device_list.online_num;
                changed = true;
            }
        } else if (node->device_type == MATTER_DEVICE_SENSOR) {
            changed = mark_sensor_node_offline_locked(node);
        } else if (node->is_online) {
            node->is_online = false;
            if (matter_device_list.online_num > 0) {
                --matter_device_list.online_num;
            }
            changed = true;
        }
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}

static void mark_target_online(const subscribe_target_t *target, bool online)
{
    for (uint8_t i = 0; i < target->endpoint_count; ++i) {
        mark_endpoint_online(target->node_id, target->endpoint_ids[i], online, target->generation);
    }
}

static void on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                      chip::TLV::TLVReader *data)
{
    if (path.mClusterId == kOnOffCluster && path.mAttributeId == kOnOffAttribute) {
        matter_light_on_report(remote_node_id, path, data);
        matter_onoff_on_report(remote_node_id, path, data);
    } else if (path.mClusterId == kLevelControlCluster || path.mClusterId == kColorControlCluster) {
        matter_light_on_report(remote_node_id, path, data);
    } else if (path.mClusterId == kDoorLockCluster) {
        matter_doorlock_on_report(remote_node_id, path, data);
    } else if (path.mClusterId == kRvcRunModeCluster || path.mClusterId == kRvcCleanModeCluster ||
               path.mClusterId == kRvcOperationalStateCluster) {
        matter_rvc_on_report(remote_node_id, path, data);
    } else if (path.mClusterId == kTemperatureCluster || path.mClusterId == kHumidityCluster ||
               path.mClusterId == kOccupancyCluster || path.mClusterId == kIlluminanceCluster) {
        matter_sensor_on_report(remote_node_id, path, data);
    }
}

class app_subscribe_command : public esp_matter::controller::subscribe_command {
public:
    app_subscribe_command(const subscribe_target_t &target, ScopedMemoryBufferWithSize<AttributePathParams> &&attr_paths)
        : subscribe_command(target.node_id, std::move(attr_paths),
                            ScopedMemoryBufferWithSize<chip::app::EventPathParams>(), 0, 600, true, on_report, nullptr,
                            nullptr, on_connection_failure, target.keep_subscription),
          m_target(target)
    {
    }

    void OnSubscriptionEstablished(chip::SubscriptionId subscription_id) override
    {
        subscribe_command::OnSubscriptionEstablished(subscription_id);
        mark_target_online(&m_target, true);
    }

    void OnError(CHIP_ERROR error) override
    {
        subscribe_command::OnError(error);
        mark_target_online(&m_target, false);
    }

    void OnDone(chip::app::ReadClient *client) override
    {
        ESP_LOGW(TAG, "Subscription ended node=0x%" PRIx64, m_target.node_id);
        mark_target_online(&m_target, false);
        subscribe_command::OnDone(client);
    }

private:
    static void on_connection_failure(void *command)
    {
        auto *cmd = static_cast<app_subscribe_command *>(command);
        ESP_LOGW(TAG, "Subscription connection failed node=0x%" PRIx64, cmd->m_target.node_id);
        mark_target_online(&cmd->m_target, false);
    }

    subscribe_target_t m_target;
};

static void subscribe_work(intptr_t arg)
{
    subscribe_target_t *target = (subscribe_target_t *)arg;
    if (!target) {
        return;
    }
    if (target->path_count == 0) {
        free(target);
        return;
    }

    ScopedMemoryBufferWithSize<AttributePathParams> attr_paths;
    attr_paths.Alloc(target->path_count);
    if (!attr_paths.Get()) {
        ESP_LOGE(TAG, "alloc subscription paths failed");
        mark_target_online(target, false);
        free(target);
        return;
    }
    for (uint8_t i = 0; i < target->path_count; ++i) {
        attr_paths[i] = AttributePathParams(target->paths[i].endpoint_id, target->paths[i].cluster_id,
                                            target->paths[i].attribute_id);
    }

    auto *cmd = chip::Platform::New<app_subscribe_command>(*target, std::move(attr_paths));
    if (!cmd) {
        ESP_LOGE(TAG, "alloc subscribe command failed");
        mark_target_online(target, false);
    } else if (cmd->send_command() != ESP_OK) {
        mark_target_online(target, false);
    }
    free(target);
}

static esp_err_t schedule_subscribe(const subscribe_target_t *source)
{
    subscribe_target_t *target = (subscribe_target_t *)calloc(1, sizeof(subscribe_target_t));
    ESP_RETURN_ON_FALSE(target, ESP_ERR_NO_MEM, TAG, "alloc subscribe target failed");
    *target = *source;
    CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(subscribe_work, (intptr_t)target);
    if (err != CHIP_NO_ERROR) {
        free(target);
        return ESP_FAIL;
    }
    return ESP_OK;
}

void matter_subscribe_invalidate(void)
{
    ++s_generation;
}

void matter_subscribe_all(bool force_all)
{
    subscribe_target_t *targets = (subscribe_target_t *)heap_caps_calloc(
        kMatterSubscribeMaxNodes, sizeof(subscribe_target_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!targets) {
        ESP_LOGE(TAG, "alloc subscription target list failed");
        return;
    }

    const uint32_t generation = force_all ? ++s_generation : s_generation;
    size_t target_count = 0;
    matter_device_list_lock();
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->device_type == MATTER_DEVICE_UNKNOWN || (!force_all && node->is_online)) {
            continue;
        }
        subscribe_target_t *target = target_for_node(targets, &target_count, node->node_id, generation);
        if (target) {
            append_device_paths(target, node);
        }
    }
    matter_device_list_unlock();

    for (size_t i = 0; i < target_count; ++i) {
        if (targets[i].path_count == 0) {
            continue;
        }
        if (schedule_subscribe(&targets[i]) != ESP_OK) {
            mark_target_online(&targets[i], false);
        }
        vTaskDelay(pdMS_TO_TICKS(kSubscribeStaggerMs));
    }
    free(targets);
}
