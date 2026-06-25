#pragma once

#include "model/device_registry.h"

#include <esp_err.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVICES_VM_SNAPSHOT_MAX_DEVICES 32

typedef enum {
    DEVICES_VM_STATE_NOT_PROVISIONED = 0,
    DEVICES_VM_STATE_IDLE,
    DEVICES_VM_STATE_FETCHING,
    DEVICES_VM_STATE_DISCOVERING,
    DEVICES_VM_STATE_SUBSCRIBING,
    DEVICES_VM_STATE_RELOAD_FAILED,
} devices_vm_state_t;

typedef struct {
    devices_vm_state_t state;
    size_t device_count;
    size_t online_count;
} devices_vm_snapshot_t;

static inline bool devices_vm_state_busy(devices_vm_state_t state)
{
    return state == DEVICES_VM_STATE_FETCHING || state == DEVICES_VM_STATE_DISCOVERING ||
           state == DEVICES_VM_STATE_SUBSCRIBING;
}

static inline bool devices_vm_state_reload_enabled(devices_vm_state_t state)
{
    return state == DEVICES_VM_STATE_IDLE || state == DEVICES_VM_STATE_RELOAD_FAILED;
}

static inline bool devices_vm_state_reload_failed(devices_vm_state_t state)
{
    return state == DEVICES_VM_STATE_RELOAD_FAILED;
}

esp_err_t devices_vm_start(void);
void devices_vm_set_provisioned(bool provisioned);
void devices_vm_set_state(devices_vm_state_t state);
void devices_vm_publish_snapshot(void);
bool devices_vm_get_status(devices_vm_snapshot_t *out);
bool devices_vm_get_snapshot(devices_vm_snapshot_t *out);
bool devices_vm_get_device(uint64_t node_id, uint16_t endpoint_id, matter_device_list_node_t *out);
bool devices_vm_copy_devices(size_t start, size_t max_count, matter_device_list_node_t *out, size_t *out_count);

void devices_vm_notify_refresh(void);
void devices_vm_notify_loading(void);
void devices_vm_notify_device_progress(void);

void devices_vm_request_reload(void);
void devices_vm_request_device_list_fetch(void);

#ifdef __cplusplus
}
#endif
