#include "app_matter_ctrl.h"
#include "model/device_registry.h"
#include "model/device_types.h"
#include "viewmodel/devices_view_model.h"
#include "model/device_discovery.h"

#include <app_rmaker_matter_controller.h>
#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_matter_controller_read_command.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>

#include <app/data-model/Decode.h>
#include <clusters/Descriptor/Attributes.h>
#include <lib/core/CHIPConfig.h>
#include <platform/PlatformManager.h>
#include <sdkconfig.h>

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <utility>

static const char *TAG = "matter_discovery";

static constexpr uint16_t kWildcardEndpoint = 0xFFFF;
static constexpr uint32_t kWildcardAttribute = 0xFFFFFFFF;
static constexpr uint32_t kDescriptorCluster = 0x001D;
static constexpr uint32_t kDeviceTypeListAttribute = 0x0000;
static constexpr uint32_t kServerListAttribute = 0x0001;
static constexpr size_t kMatterDeviceListMaxDevices = CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES <
                                                      CONFIG_MAX_EXCHANGE_CONTEXTS
                                                      ? CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES
                                                      : CONFIG_MAX_EXCHANGE_CONTEXTS;
static constexpr size_t kDescriptorMaxPendingReads = kMatterDeviceListMaxDevices;
static constexpr int64_t kDescriptorReadTimeoutMs = 5000;

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    uint32_t attribute_id;
    uint32_t read_id;
} descriptor_read_target_t;

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    uint32_t attribute_id;
    uint32_t read_id;
    int64_t started_at_ms;
    bool active;
} descriptor_pending_read_t;

static constexpr size_t kDiscoveryNodeStorageBytes = kMatterDeviceListMaxDevices * sizeof(matter_discovery_node_t);
static constexpr size_t kDescriptorReadQueueStorageBytes = kDescriptorMaxPendingReads * sizeof(
                                                               descriptor_read_target_t);
static constexpr size_t kDescriptorPendingReadStorageBytes = kDescriptorMaxPendingReads * sizeof(
                                                                 descriptor_pending_read_t);

static matter_discovery_node_t *s_discovery_nodes;
static matter_discovery_node_t *s_rebuild_nodes;
static matter_discovery_node_t *s_prune_nodes;
static size_t s_discovery_node_count;
static descriptor_read_target_t *s_descriptor_read_queue;
static size_t s_descriptor_read_count;
static size_t s_descriptor_next_read_index;
static descriptor_pending_read_t *s_descriptor_pending_reads;
static descriptor_pending_read_t *s_descriptor_timed_out_reads;
static uint32_t s_next_descriptor_read_id;
static size_t s_pending_descriptor_reads;
static bool s_discovery_running;
static TimerHandle_t s_descriptor_timeout_timer;

static esp_err_t schedule_descriptor_read(uint64_t node_id, uint16_t endpoint_id, uint32_t attribute_id,
                                          bool pending_counted);
static void schedule_next_descriptor_read(void);

static bool ensure_discovery_storage(void)
{
    if (s_discovery_nodes && s_rebuild_nodes && s_prune_nodes && s_descriptor_read_queue &&
            s_descriptor_pending_reads && s_descriptor_timed_out_reads) {
        return true;
    }

    s_discovery_nodes = (matter_discovery_node_t *)heap_caps_calloc(kMatterDeviceListMaxDevices,
                                                                    sizeof(*s_discovery_nodes),
                                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_rebuild_nodes = (matter_discovery_node_t *)heap_caps_calloc(kMatterDeviceListMaxDevices,
                                                                  sizeof(*s_rebuild_nodes),
                                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_prune_nodes = (matter_discovery_node_t *)heap_caps_calloc(kMatterDeviceListMaxDevices,
                                                                sizeof(*s_prune_nodes),
                                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_descriptor_read_queue = (descriptor_read_target_t *)heap_caps_calloc(kDescriptorMaxPendingReads,
                                                                           sizeof(*s_descriptor_read_queue),
                                                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_descriptor_pending_reads = (descriptor_pending_read_t *)heap_caps_calloc(kDescriptorMaxPendingReads,
                                                                               sizeof(*s_descriptor_pending_reads),
                                                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_descriptor_timed_out_reads = (descriptor_pending_read_t *)heap_caps_calloc(kDescriptorMaxPendingReads,
                                                                                 sizeof(*s_descriptor_timed_out_reads),
                                                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (s_discovery_nodes && s_rebuild_nodes && s_prune_nodes && s_descriptor_read_queue &&
            s_descriptor_pending_reads && s_descriptor_timed_out_reads) {
        return true;
    }

    heap_caps_free(s_discovery_nodes);
    heap_caps_free(s_rebuild_nodes);
    heap_caps_free(s_prune_nodes);
    heap_caps_free(s_descriptor_read_queue);
    heap_caps_free(s_descriptor_pending_reads);
    heap_caps_free(s_descriptor_timed_out_reads);
    s_discovery_nodes = nullptr;
    s_rebuild_nodes = nullptr;
    s_prune_nodes = nullptr;
    s_descriptor_read_queue = nullptr;
    s_descriptor_pending_reads = nullptr;
    s_descriptor_timed_out_reads = nullptr;
    return false;
}

static bool queue_descriptor_read_locked(uint64_t node_id, uint16_t endpoint_id, uint32_t attribute_id)
{
    if (s_descriptor_read_count >= kDescriptorMaxPendingReads) {
        ESP_LOGW(TAG, "Descriptor queue full; dropping node=0x%" PRIx64 " endpoint=%u attribute=0x%04" PRIx32,
                 node_id, endpoint_id, attribute_id);
        return false;
    }
    descriptor_read_target_t *target = &s_descriptor_read_queue[s_descriptor_read_count++];
    target->node_id = node_id;
    target->endpoint_id = endpoint_id;
    target->attribute_id = attribute_id;
    ++s_pending_descriptor_reads;
    return true;
}

static const matter_discovery_node_t *find_discovery_node(uint64_t node_id)
{
    if (!s_discovery_nodes) {
        return nullptr;
    }
    for (size_t i = 0; i < s_discovery_node_count; ++i) {
        if (s_discovery_nodes[i].node_id == node_id) {
            return &s_discovery_nodes[i];
        }
    }
    return nullptr;
}

static const char *rainmaker_name_for_node(uint64_t node_id)
{
    const matter_discovery_node_t *node = find_discovery_node(node_id);
    return node ? node->name : nullptr;
}

static bool node_has_rainmaker_endpoint(const matter_discovery_node_t *node, uint16_t endpoint_id)
{
    for (uint8_t i = 0; i < node->endpoint_count; ++i) {
        if (node->endpoints[i].endpoint_id == endpoint_id) {
            return true;
        }
    }
    return false;
}

static bool add_rainmaker_endpoint(matter_discovery_node_t *node, const endpoint_entry_t *endpoint)
{
    if (!node || !endpoint || node_has_rainmaker_endpoint(node, endpoint->endpoint_id) ||
            node->endpoint_count >= ESP_MATTER_DEVICE_MAX_ENDPOINT) {
        return false;
    }
    node->endpoints[node->endpoint_count++] = *endpoint;
    if (!node->name[0] && endpoint->device_name[0]) {
        snprintf(node->name, sizeof(node->name), "%s", endpoint->device_name);
    }
    return true;
}

static bool cache_has_typed_node_locked(uint64_t node_id)
{
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->node_id == node_id && node->device_type != MATTER_DEVICE_UNKNOWN) {
            return true;
        }
    }
    return false;
}

static void descriptor_timeout_timer_cb(TimerHandle_t timer);

static bool ensure_descriptor_timeout_timer(void)
{
    if (!s_descriptor_timeout_timer) {
        s_descriptor_timeout_timer = xTimerCreate("desc_to", pdMS_TO_TICKS(1000), pdTRUE, NULL,
                                                  descriptor_timeout_timer_cb);
    }
    return s_descriptor_timeout_timer != NULL;
}

static uint32_t next_descriptor_read_id(void)
{
    uint32_t id = ++s_next_descriptor_read_id;
    if (id == 0) {
        id = ++s_next_descriptor_read_id;
    }
    return id;
}

static uint32_t register_descriptor_read_locked(uint64_t node_id, uint16_t endpoint_id, uint32_t attribute_id,
                                                bool pending_counted)
{
    for (size_t i = 0; i < kDescriptorMaxPendingReads; ++i) {
        descriptor_pending_read_t *read = &s_descriptor_pending_reads[i];
        if (!read->active) {
            if (!pending_counted) {
                ++s_pending_descriptor_reads;
            }
            read->node_id = node_id;
            read->endpoint_id = endpoint_id;
            read->attribute_id = attribute_id;
            read->read_id = next_descriptor_read_id();
            read->started_at_ms = esp_timer_get_time() / 1000;
            read->active = true;
            return read->read_id;
        }
    }
    return 0;
}

static bool mark_descriptor_read_finished(uint32_t read_id, uint64_t node_id, uint16_t endpoint_id,
                                          uint32_t attribute_id)
{
    bool found = false;
    matter_device_list_lock();
    for (size_t i = 0; i < kDescriptorMaxPendingReads; ++i) {
        descriptor_pending_read_t *read = &s_descriptor_pending_reads[i];
        if (!read->active || read->node_id != node_id || read->endpoint_id != endpoint_id ||
                read->attribute_id != attribute_id) {
            continue;
        }
        if (read_id != 0 && read->read_id != read_id) {
            continue;
        }
        read->active = false;
        found = true;
        break;
    }
    matter_device_list_unlock();
    return found;
}

static void descriptor_read_finished(void)
{
    bool complete = false;
    bool schedule_next = false;
    size_t device_num = 0;
    matter_device_list_lock();
    if (s_pending_descriptor_reads > 0) {
        --s_pending_descriptor_reads;
    }
    if (s_discovery_running && s_pending_descriptor_reads == 0) {
        s_discovery_running = false;
        device_num = matter_device_list.device_num;
        complete = true;
    } else if (s_discovery_running && s_descriptor_next_read_index < s_descriptor_read_count) {
        schedule_next = true;
    }
    matter_device_list_unlock();

    if (complete) {
        devices_vm_set_state(DEVICES_VM_STATE_IDLE);
        if (s_descriptor_timeout_timer) {
            xTimerStop(s_descriptor_timeout_timer, 0);
        }
        ESP_LOGI(TAG, "Matter descriptor discovery complete: %zu UI entries", device_num);
        matter_ctrl_on_device_discovery_complete();
    } else if (schedule_next) {
        schedule_next_descriptor_read();
    }
}

static void descriptor_read_done(uint64_t remote_node_id,
                                 const chip::Platform::ScopedMemoryBufferWithSize<chip::app::AttributePathParams> &attr_paths,
                                 const chip::Platform::ScopedMemoryBufferWithSize<chip::app::EventPathParams> &event_paths)
{
    (void)event_paths;
    (void)attr_paths;
    if (mark_descriptor_read_finished(0, remote_node_id, kWildcardEndpoint, kWildcardAttribute)) {
        descriptor_read_finished();
    } else {
        ESP_LOGW(TAG, "Ignoring stale descriptor read done node=0x%" PRIx64, remote_node_id);
    }
}

static void descriptor_timeout_timer_cb(TimerHandle_t timer)
{
    (void)timer;
    size_t timed_out_count = 0;
    bool has_active = false;
    const int64_t now_ms = esp_timer_get_time() / 1000;

    if (!matter_device_list_try_lock()) {
        return;
    }
    if (!s_discovery_running) {
        matter_device_list_unlock();
        if (s_descriptor_timeout_timer) {
            xTimerStop(s_descriptor_timeout_timer, 0);
        }
        return;
    }
    for (size_t i = 0; i < kDescriptorMaxPendingReads; ++i) {
        descriptor_pending_read_t *read = &s_descriptor_pending_reads[i];
        if (!read->active) {
            continue;
        }
        if (now_ms - read->started_at_ms >= kDescriptorReadTimeoutMs) {
            s_descriptor_timed_out_reads[timed_out_count++] = *read;
            read->active = false;
        } else {
            has_active = true;
        }
    }
    matter_device_list_unlock();

    for (size_t i = 0; i < timed_out_count; ++i) {
        const descriptor_pending_read_t *read = &s_descriptor_timed_out_reads[i];
        ESP_LOGW(TAG, "Descriptor read timeout node=0x%" PRIx64, read->node_id);
        descriptor_read_finished();
    }

    if (!has_active && timed_out_count == 0 && s_descriptor_timeout_timer) {
        xTimerStop(s_descriptor_timeout_timer, 0);
    }
}

static void on_descriptor_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                                 chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kDescriptorCluster) {
        return;
    }

    const char *rainmaker_name = rainmaker_name_for_node(remote_node_id);

    if (path.mAttributeId == kDeviceTypeListAttribute) {
        chip::app::Clusters::Descriptor::Attributes::DeviceTypeList::TypeInfo::DecodableType device_types;
        CHIP_ERROR err = chip::app::DataModel::Decode(*data, device_types);
        if (err != CHIP_NO_ERROR) {
            ESP_LOGW(TAG, "Decode DeviceTypeList failed for node=0x%" PRIx64 " endpoint=%u: %s", remote_node_id,
                     path.mEndpointId, chip::ErrorStr(err));
            return;
        }

        auto it = device_types.begin();
        while (it.Next()) {
            const auto &device_type = it.GetValue();
            matter_device_type_t mapped_type = matter_device_type_from_spec_id((uint32_t)device_type.deviceType);
            if (mapped_type != MATTER_DEVICE_UNKNOWN) {
                if (matter_device_list_add_discovered_endpoint(remote_node_id, path.mEndpointId,
                                                               (uint32_t)device_type.deviceType, mapped_type,
                                                               rainmaker_name)) {
                    matter_ctrl_on_device_discovery_progress();
                }
                if (mapped_type != MATTER_DEVICE_SENSOR) {
                    break;
                }
            }
        }
        if (it.GetStatus() != CHIP_NO_ERROR) {
            ESP_LOGW(TAG, "Iterate DeviceTypeList failed for node=0x%" PRIx64 " endpoint=%u: %s", remote_node_id,
                     path.mEndpointId, chip::ErrorStr(it.GetStatus()));
        }
        return;
    }

    if (path.mAttributeId == kServerListAttribute) {
        chip::app::Clusters::Descriptor::Attributes::ServerList::TypeInfo::DecodableType server_list;
        CHIP_ERROR err = chip::app::DataModel::Decode(*data, server_list);
        if (err != CHIP_NO_ERROR) {
            ESP_LOGW(TAG, "Decode ServerList failed for node=0x%" PRIx64 " endpoint=%u: %s", remote_node_id,
                     path.mEndpointId, chip::ErrorStr(err));
            return;
        }

        auto it = server_list.begin();
        while (it.Next()) {
            const uint32_t cluster_id = (uint32_t)it.GetValue();
            if (matter_device_list_add_discovered_sensor_cluster(remote_node_id, path.mEndpointId, cluster_id,
                                                                 rainmaker_name)) {
                matter_ctrl_on_device_discovery_progress();
            }
        }
        if (it.GetStatus() != CHIP_NO_ERROR) {
            ESP_LOGW(TAG, "Iterate ServerList failed for node=0x%" PRIx64 " endpoint=%u: %s", remote_node_id,
                     path.mEndpointId, chip::ErrorStr(it.GetStatus()));
        }
        return;
    }
}

static void descriptor_read_work(intptr_t arg)
{
    descriptor_read_target_t *target = (descriptor_read_target_t *)arg;
    if (!target) {
        return;
    }

    chip::Platform::ScopedMemoryBufferWithSize<chip::app::AttributePathParams> attr_paths;
    chip::Platform::ScopedMemoryBufferWithSize<chip::app::EventPathParams> event_paths;
    attr_paths.Alloc(2);
    if (!attr_paths.Get()) {
        ESP_LOGE(TAG, "alloc descriptor attribute paths failed");
        if (mark_descriptor_read_finished(target->read_id, target->node_id, target->endpoint_id, target->attribute_id)) {
            descriptor_read_finished();
        }
        free(target);
        return;
    }
    attr_paths[0] = chip::app::AttributePathParams(kWildcardEndpoint, kDescriptorCluster, kDeviceTypeListAttribute);
    attr_paths[1] = chip::app::AttributePathParams(kWildcardEndpoint, kDescriptorCluster, kServerListAttribute);

    auto *cmd = chip::Platform::New<esp_matter::controller::read_command>(
                    target->node_id, std::move(attr_paths), std::move(event_paths), on_descriptor_report, descriptor_read_done,
                    nullptr);
    if (!cmd) {
        if (mark_descriptor_read_finished(target->read_id, target->node_id, target->endpoint_id, target->attribute_id)) {
            descriptor_read_finished();
        }
        free(target);
        return;
    }
    if (cmd->send_command() != ESP_OK) {
        if (mark_descriptor_read_finished(target->read_id, target->node_id, target->endpoint_id, target->attribute_id)) {
            descriptor_read_finished();
        }
    }
    free(target);
}

static esp_err_t schedule_descriptor_read(uint64_t node_id, uint16_t endpoint_id, uint32_t attribute_id,
                                          bool pending_counted)
{
    descriptor_read_target_t *target = (descriptor_read_target_t *)calloc(1, sizeof(descriptor_read_target_t));
    if (!target) {
        if (pending_counted) {
            descriptor_read_finished();
        }
        ESP_LOGE(TAG, "alloc descriptor read target failed");
        return ESP_ERR_NO_MEM;
    }
    target->node_id = node_id;
    target->endpoint_id = endpoint_id;
    target->attribute_id = attribute_id;

    matter_device_list_lock();
    target->read_id = register_descriptor_read_locked(node_id, endpoint_id, attribute_id, pending_counted);
    matter_device_list_unlock();
    if (target->read_id == 0) {
        ESP_LOGW(TAG, "Too many descriptor reads; dropping node=0x%" PRIx64 " endpoint=%u attribute=0x%04" PRIx32,
                 node_id, endpoint_id, attribute_id);
        free(target);
        if (pending_counted) {
            descriptor_read_finished();
        }
        return ESP_ERR_NO_MEM;
    }

    if (!ensure_descriptor_timeout_timer() || xTimerStart(s_descriptor_timeout_timer, 0) != pdPASS) {
        ESP_LOGW(TAG, "Failed to start descriptor timeout timer");
        if (mark_descriptor_read_finished(target->read_id, node_id, endpoint_id, attribute_id)) {
            descriptor_read_finished();
        }
        free(target);
        return ESP_FAIL;
    }

    CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(descriptor_read_work, (intptr_t)target);
    if (err != CHIP_NO_ERROR) {
        free(target);
        if (mark_descriptor_read_finished(0, node_id, endpoint_id, attribute_id)) {
            descriptor_read_finished();
        }
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void schedule_next_descriptor_read(void)
{
    descriptor_read_target_t next = {};
    matter_device_list_lock();
    if (!s_discovery_running || s_descriptor_next_read_index >= s_descriptor_read_count) {
        matter_device_list_unlock();
        return;
    }
    next = s_descriptor_read_queue[s_descriptor_next_read_index++];
    matter_device_list_unlock();

    ESP_ERROR_CHECK_WITHOUT_ABORT(schedule_descriptor_read(next.node_id, next.endpoint_id, next.attribute_id, true));
}

esp_err_t matter_device_discovery_rebuild(matter_device_t *dev_list, bool prune_removed)
{
    if (!ensure_discovery_storage()) {
        ESP_LOGE(TAG, "Failed to allocate Matter discovery storage in PSRAM");
        devices_vm_set_state(DEVICES_VM_STATE_IDLE);
        app_rmaker_free_matter_device_list(dev_list);
        return ESP_ERR_NO_MEM;
    }

    if (!dev_list) {
        ESP_LOGW(TAG, "No Matter devices returned; network error or no RainMaker devices added");
        return ESP_ERR_NOT_FOUND;
    }

    matter_discovery_node_t *discovered_nodes = s_rebuild_nodes;
    memset(discovered_nodes, 0, kDiscoveryNodeStorageBytes);
    size_t node_count = 0;
    for (matter_device_t *dev = dev_list; dev; dev = dev->next) {
        bool known = false;
        size_t node_index = node_count;
        for (size_t i = 0; i < node_count; ++i) {
            if (discovered_nodes[i].node_id == dev->node_id) {
                known = true;
                node_index = i;
                break;
            }
        }
        if (!known && node_count < kMatterDeviceListMaxDevices) {
            discovered_nodes[node_count].node_id = dev->node_id;
            node_index = node_count++;
        }
        if (node_index < node_count) {
            discovered_nodes[node_index].is_rainmaker_device =
                discovered_nodes[node_index].is_rainmaker_device || dev->is_rainmaker_device;
            discovered_nodes[node_index].is_metadata_fetched =
                discovered_nodes[node_index].is_metadata_fetched || dev->is_metadata_fetched;
            discovered_nodes[node_index].has_rainmaker_endpoints =
                discovered_nodes[node_index].has_rainmaker_endpoints || dev->endpoint_count > 0;
            if (!discovered_nodes[node_index].name[0] && dev->endpoints[0].device_name[0]) {
                snprintf(discovered_nodes[node_index].name, sizeof(discovered_nodes[node_index].name), "%s",
                         dev->endpoints[0].device_name);
            }
            for (uint8_t i = 0; i < dev->endpoint_count && i < ESP_MATTER_DEVICE_MAX_ENDPOINT; ++i) {
                add_rainmaker_endpoint(&discovered_nodes[node_index], &dev->endpoints[i]);
            }
        }
    }
    app_rmaker_free_matter_device_list(dev_list);

    matter_discovery_node_t *prune_nodes = s_prune_nodes;
    const size_t prune_node_count = node_count;
    memset(prune_nodes, 0, kDiscoveryNodeStorageBytes);
    memcpy(prune_nodes, discovered_nodes, prune_node_count * sizeof(prune_nodes[0]));

    matter_device_list_lock();
    if (s_discovery_running) {
        matter_device_list_unlock();
        app_rmaker_free_matter_device_list(dev_list);
        ESP_LOGW(TAG, "Descriptor discovery already running");
        return ESP_ERR_INVALID_STATE;
    }
    size_t write_index = 0;
    for (size_t i = 0; i < node_count; ++i) {
        const bool has_typed_cache = cache_has_typed_node_locked(discovered_nodes[i].node_id);
        if (!discovered_nodes[i].has_rainmaker_endpoints && !has_typed_cache) {
            continue;
        }
        if (write_index != i) {
            discovered_nodes[write_index] = discovered_nodes[i];
        }
        ++write_index;
    }
    node_count = write_index;
    if (prune_removed) {
        matter_device_list_prune_removed_locked(prune_nodes, prune_node_count);
        matter_device_list_clear_unknown_locked();
    }
    matter_device_list_add_rainmaker_placeholders_locked(discovered_nodes, node_count);
    memset(s_discovery_nodes, 0, kDiscoveryNodeStorageBytes);
    memcpy(s_discovery_nodes, discovered_nodes, node_count * sizeof(discovered_nodes[0]));
    s_discovery_node_count = node_count;
    memset(s_descriptor_pending_reads, 0, kDescriptorPendingReadStorageBytes);
    memset(s_descriptor_read_queue, 0, kDescriptorReadQueueStorageBytes);
    if (s_descriptor_timeout_timer) {
        xTimerStop(s_descriptor_timeout_timer, 0);
    }
    s_descriptor_read_count = 0;
    s_descriptor_next_read_index = 0;
    s_pending_descriptor_reads = 0;
    for (size_t i = 0; i < node_count; ++i) {
        queue_descriptor_read_locked(discovered_nodes[i].node_id, kWildcardEndpoint, kWildcardAttribute);
    }
    const size_t descriptor_read_count = s_descriptor_read_count;
    s_discovery_running = descriptor_read_count > 0;
    matter_device_list_unlock();
    devices_vm_set_state(descriptor_read_count > 0 ? DEVICES_VM_STATE_DISCOVERING : DEVICES_VM_STATE_IDLE);

    ESP_LOGI(TAG, "Starting descriptor discovery for %zu Matter nodes (%zu node reads)", node_count,
             descriptor_read_count);
    if (descriptor_read_count == 0) {
        devices_vm_set_state(DEVICES_VM_STATE_IDLE);
        matter_ctrl_on_device_discovery_complete();
        return ESP_OK;
    }
    schedule_next_descriptor_read();
    return ESP_OK;
}

bool matter_device_discovery_is_running(void)
{
    bool running;
    matter_device_list_lock();
    running = s_discovery_running;
    matter_device_list_unlock();
    return running;
}

bool matter_device_discovery_is_running_locked(void)
{
    return s_discovery_running;
}
