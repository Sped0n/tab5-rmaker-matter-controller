#include "viewmodel/devices_view_model.h"

#include "app_matter_ctrl.h"
#include "model/device_discovery.h"
#include "ui_main.h"

#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <string.h>

static const char *TAG = "devices_vm";

static SemaphoreHandle_t s_snapshot_mutex;
static portMUX_TYPE s_snapshot_mutex_mux = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_status_mux = portMUX_INITIALIZER_UNLOCKED;
static devices_vm_snapshot_t s_status;
static matter_device_list_node_t *s_snapshot_devices;
static bool s_snapshot_alloc_failed_logged;

static SemaphoreHandle_t get_snapshot_mutex(void)
{
    if (!s_snapshot_mutex) {
        SemaphoreHandle_t mutex = xSemaphoreCreateMutex();
        if (!mutex) {
            return NULL;
        }
        portENTER_CRITICAL(&s_snapshot_mutex_mux);
        if (!s_snapshot_mutex) {
            s_snapshot_mutex = mutex;
            mutex = NULL;
        }
        portEXIT_CRITICAL(&s_snapshot_mutex_mux);
        if (mutex) {
            vSemaphoreDelete(mutex);
        }
    }
    return s_snapshot_mutex;
}

static bool snapshot_try_lock(void)
{
    SemaphoreHandle_t mutex = get_snapshot_mutex();
    if (!mutex) {
        ESP_LOGE(TAG, "Failed to create snapshot mutex");
        return false;
    }
    return xSemaphoreTake(mutex, 0) == pdTRUE;
}

static void snapshot_unlock(void)
{
    xSemaphoreGive(s_snapshot_mutex);
}

static bool ensure_snapshot_devices(void)
{
    if (s_snapshot_devices) {
        return true;
    }
    s_snapshot_devices = (matter_device_list_node_t *)heap_caps_calloc(
        DEVICES_VM_SNAPSHOT_MAX_DEVICES, sizeof(matter_device_list_node_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_snapshot_devices && !s_snapshot_alloc_failed_logged) {
        ESP_LOGE(TAG, "Failed to allocate backend device snapshot in PSRAM");
        s_snapshot_alloc_failed_logged = true;
    }
    return s_snapshot_devices != NULL;
}

void devices_vm_set_provisioned(bool provisioned)
{
    portENTER_CRITICAL(&s_status_mux);
    s_status.state = provisioned ? DEVICES_VM_STATE_IDLE : DEVICES_VM_STATE_NOT_PROVISIONED;
    portEXIT_CRITICAL(&s_status_mux);
}

void devices_vm_set_state(devices_vm_state_t state)
{
    portENTER_CRITICAL(&s_status_mux);
    s_status.state = state;
    portEXIT_CRITICAL(&s_status_mux);
}

void devices_vm_publish_snapshot(void)
{
    size_t device_count = 0;
    size_t online_count = 0;
    bool copied_devices = false;

    if (snapshot_try_lock()) {
        const bool can_copy_devices = ensure_snapshot_devices();
        if (can_copy_devices && matter_device_list_try_lock()) {
            memset(s_snapshot_devices, 0, DEVICES_VM_SNAPSHOT_MAX_DEVICES * sizeof(s_snapshot_devices[0]));
            size_t count = 0;
            for (matter_device_list_node_t *node = matter_device_list.dev_list;
                 node && count < DEVICES_VM_SNAPSHOT_MAX_DEVICES; node = node->next) {
                s_snapshot_devices[count] = *node;
                s_snapshot_devices[count].next = NULL;
                if (node->is_online) {
                    ++online_count;
                }
                ++count;
            }
            device_count = count;
            copied_devices = true;
            matter_device_list_unlock();
        }
        snapshot_unlock();
    }

    if (copied_devices) {
        portENTER_CRITICAL(&s_status_mux);
        s_status.device_count = device_count;
        s_status.online_count = online_count;
        portEXIT_CRITICAL(&s_status_mux);
    }
}

bool devices_vm_get_status(devices_vm_snapshot_t *out)
{
    if (!out) {
        return false;
    }
    portENTER_CRITICAL(&s_status_mux);
    *out = s_status;
    portEXIT_CRITICAL(&s_status_mux);
    return true;
}

bool devices_vm_get_snapshot(devices_vm_snapshot_t *out)
{
    return devices_vm_get_status(out);
}

bool devices_vm_get_device(uint64_t node_id, uint16_t endpoint_id, matter_device_list_node_t *out)
{
    if (!out || !snapshot_try_lock()) {
        return false;
    }
    bool found = false;
    devices_vm_snapshot_t status;
    devices_vm_get_status(&status);
    for (size_t i = 0; s_snapshot_devices && i < status.device_count; ++i) {
        const matter_device_list_node_t *node = &s_snapshot_devices[i];
        if (node->node_id != node_id) {
            continue;
        }
        if (node->endpoint_id == endpoint_id) {
            *out = *node;
            out->next = NULL;
            found = true;
            break;
        }
        if (node->device_type == MATTER_DEVICE_SENSOR) {
            for (size_t kind = 0; kind < MATTER_SENSOR_KIND_COUNT; ++kind) {
                const matter_sensor_kind_t sensor_kind = (matter_sensor_kind_t)kind;
                if (matter_sensor_present(&node->state.sensor, sensor_kind) &&
                    matter_sensor_endpoint(&node->state.sensor, sensor_kind) == endpoint_id) {
                    *out = *node;
                    out->next = NULL;
                    found = true;
                    break;
                }
            }
            if (found) {
                break;
            }
        }
    }
    snapshot_unlock();
    return found;
}

bool devices_vm_copy_devices(size_t start, size_t max_count, matter_device_list_node_t *out, size_t *out_count)
{
    if (out_count) {
        *out_count = 0;
    }
    if (!out || !out_count || max_count == 0 || !snapshot_try_lock()) {
        return false;
    }
    devices_vm_snapshot_t status;
    devices_vm_get_status(&status);
    if (!s_snapshot_devices || start >= status.device_count) {
        snapshot_unlock();
        return true;
    }
    size_t count = status.device_count - start;
    if (count > max_count) {
        count = max_count;
    }
    memcpy(out, &s_snapshot_devices[start], count * sizeof(out[0]));
    for (size_t i = 0; i < count; ++i) {
        out[i].next = NULL;
    }
    *out_count = count;
    snapshot_unlock();
    return true;
}

void devices_vm_notify_refresh(void)
{
    devices_vm_publish_snapshot();
    matter_ctrl_arm_retries_if_needed();
    ui_matter_config_update_cb(matter_ctrl_is_provisioned() ? UI_MATTER_EVT_REFRESH : UI_MATTER_EVT_LOADING);
}

void devices_vm_notify_loading(void)
{
    devices_vm_publish_snapshot();
    ui_matter_config_update_cb(UI_MATTER_EVT_LOADING);
}

void devices_vm_notify_device_progress(void)
{
    devices_vm_publish_snapshot();
    ui_matter_device_progress_update_cb();
}
