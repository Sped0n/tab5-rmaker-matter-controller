#include "devices/onoff.h"

#include "model/device_registry.h"
#include "viewmodel/devices_view_model.h"

#include <esp_check.h>
#include <esp_log.h>
#include <esp_matter_controller_cluster_command.h>

#include <app/data-model/Decode.h>
#include <platform/PlatformManager.h>

#include <stdlib.h>

using namespace chip::app::Clusters;

static const char *TAG = "matter_onoff";

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    bool onoff;
} onoff_target_t;

static void notify_refresh(void)
{
    devices_vm_notify_refresh();
}

void matter_onoff_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                            chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != OnOff::Id || path.mAttributeId != OnOff::Attributes::OnOff::Id) {
        return;
    }
    bool onoff = false;
    CHIP_ERROR err = chip::app::DataModel::Decode(*data, onoff);
    if (err != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Decode OnOff failed: %s", chip::ErrorStr(err));
        return;
    }
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node && node->device_type == MATTER_DEVICE_SWITCH) {
        if (!node->is_online) {
            node->is_online = true;
            ++matter_device_list.online_num;
            changed = true;
        }
        if (node->state.switch_device.onoff != onoff) {
            node->state.switch_device.onoff = onoff;
            changed = true;
        }
    }
    matter_device_list_unlock();
    if (changed) {
        notify_refresh();
    }
}

static void update_onoff_cache(uint64_t node_id, uint16_t endpoint_id, bool onoff)
{
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
    if (node && node->device_type == MATTER_DEVICE_LIGHT && node->state.light.onoff != onoff) {
        node->state.light.onoff = onoff;
        changed = true;
    } else if (node && node->device_type == MATTER_DEVICE_SWITCH && node->state.switch_device.onoff != onoff) {
        node->state.switch_device.onoff = onoff;
        changed = true;
    }
    matter_device_list_unlock();
    if (changed) {
        notify_refresh();
    }
}

static void set_onoff_work(intptr_t arg)
{
    onoff_target_t *target = (onoff_target_t *)arg;
    ESP_RETURN_VOID_ON_FALSE(target, TAG, "OnOff target is NULL");
    auto on_success = [](void *, const chip::app::ConcreteCommandPath &, const chip::app::StatusIB &status,
                         chip::TLV::TLVReader *) {
        if (!status.IsSuccess()) {
            ESP_LOGW(TAG, "OnOff command returned failure");
        }
    };
    auto on_error = [](void *, CHIP_ERROR error) { ESP_LOGW(TAG, "OnOff command failed: %s", chip::ErrorStr(error)); };
    const uint32_t command_id = target->onoff ? OnOff::Commands::On::Id : OnOff::Commands::Off::Id;
    auto *cmd = chip::Platform::New<esp_matter::controller::cluster_command>(
        target->node_id, target->endpoint_id, OnOff::Id, command_id, nullptr, chip::NullOptional, on_success, on_error);
    if (cmd) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(cmd->send_command());
    }
    free(target);
}

esp_err_t matter_onoff_set(uint64_t node_id, uint16_t endpoint_id, bool onoff)
{
    onoff_target_t *target = (onoff_target_t *)calloc(1, sizeof(onoff_target_t));
    ESP_RETURN_ON_FALSE(target, ESP_ERR_NO_MEM, TAG, "alloc target failed");
    target->node_id = node_id;
    target->endpoint_id = endpoint_id;
    target->onoff = onoff;
    CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(set_onoff_work, (intptr_t)target);
    if (err != CHIP_NO_ERROR) {
        free(target);
        return ESP_FAIL;
    }
    update_onoff_cache(node_id, endpoint_id, onoff);
    return ESP_OK;
}
