#include "devices/doorlock.h"

#include "model/device_registry.h"
#include "viewmodel/devices_view_model.h"
#include "ui_main.h"

#include <esp_log.h>

#include <app/data-model/Decode.h>

static const char *TAG = "matter_doorlock";
static constexpr uint32_t kDoorLockCluster = 0x0101;
static constexpr uint32_t kLockStateAttribute = 0x0000;

const char *matter_doorlock_state_name(unsigned state)
{
    switch (state) {
    case 0:
        return "Not fully locked";
    case 1:
        return "Locked";
    case 2:
        return "Unlocked";
    case 3:
        return "Unlatched";
    default:
        return "Unknown";
    }
}

void matter_doorlock_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                               chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kDoorLockCluster || path.mAttributeId != kLockStateAttribute) {
        return;
    }
    uint8_t lock_state = 0xFF;
    CHIP_ERROR err = chip::app::DataModel::Decode(*data, lock_state);
    if (err != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Decode LockState failed: %s", chip::ErrorStr(err));
        return;
    }

    bool changed = false;
    char name[33] = {0};
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node) {
        if (!node->is_online) {
            node->is_online = true;
            ++matter_device_list.online_num;
            changed = true;
        }
        if (node->state.door_lock.lock_state != lock_state) {
            node->state.door_lock.lock_state = lock_state;
            strlcpy(name, node->name, sizeof(name));
            changed = true;
        }
    }
    matter_device_list_unlock();

    if (changed) {
        devices_vm_notify_refresh();
        ui_matter_show_lock_banner(name, matter_doorlock_state_name(lock_state));
    }
}
