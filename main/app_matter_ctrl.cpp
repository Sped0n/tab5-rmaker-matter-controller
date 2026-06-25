#include "app_matter_ctrl.h"

#include "app_subscription.h"
#include "model/device_catalog.h"
#include "model/device_discovery.h"
#include "model/device_registry.h"
#include "viewmodel/devices_view_model.h"

#include <app_rmaker_matter_controller.h>
#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_matter_controller_subscribe_command.h>
#include <esp_log.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <lib/core/CHIPConfig.h>
#include <nvs_flash.h>
#include <platform/PlatformManager.h>
#include <sdkconfig.h>

#include <inttypes.h>
#include <string.h>

static const char *TAG = "app_matter_ctrl";
static char s_qr_payload[192];
static bool s_is_provisioned;
static TaskHandle_t s_backend_task_handle;
static matter_device_t *s_pending_device_list;

typedef enum {
    BACKEND_STATE_IDLE,
    BACKEND_STATE_FETCHING,
    BACKEND_STATE_RELOAD_FETCHING,
    BACKEND_STATE_REBUILDING,
    BACKEND_STATE_RELOAD_REBUILDING,
    BACKEND_STATE_SUBSCRIBING,
    BACKEND_STATE_SUBSCRIBING_ALL,
} backend_state_t;

typedef enum {
    BACKEND_RETRY_NONE,
    BACKEND_RETRY_FETCH,
    BACKEND_RETRY_DISCOVERY,
    BACKEND_RETRY_SUBSCRIBE,
} backend_retry_t;

static backend_state_t s_backend_state;
static backend_retry_t s_backend_retry;
static portMUX_TYPE s_backend_state_mux = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_pending_device_list_mux = portMUX_INITIALIZER_UNLOCKED;

enum backend_work_t : uint32_t {
    BACKEND_WORK_REBUILD = 1U << 0,
    BACKEND_WORK_FETCH = 1U << 1,
    BACKEND_WORK_RELOAD = 1U << 2,
    BACKEND_WORK_SUBSCRIBE = 1U << 3,
};

static constexpr uint32_t kSubscribeShutdownSettleMs = 300;
static constexpr uint32_t kFetchRetryMs = 10000;
static constexpr uint32_t kBackendRetryMs = 180000;

static constexpr size_t kMatterDeviceListMaxDevices = CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES <
                                                      CONFIG_MAX_EXCHANGE_CONTEXTS
                                                      ? CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES
                                                      : CONFIG_MAX_EXCHANGE_CONTEXTS;

static backend_state_t get_backend_state(void)
{
    backend_state_t state;
    portENTER_CRITICAL(&s_backend_state_mux);
    state = s_backend_state;
    portEXIT_CRITICAL(&s_backend_state_mux);
    return state;
}

static backend_state_t set_backend_state(backend_state_t state)
{
    backend_state_t previous;
    portENTER_CRITICAL(&s_backend_state_mux);
    previous = s_backend_state;
    s_backend_state = state;
    portEXIT_CRITICAL(&s_backend_state_mux);
    return previous;
}

static bool backend_state_is_subscribing(backend_state_t state)
{
    return state == BACKEND_STATE_SUBSCRIBING || state == BACKEND_STATE_SUBSCRIBING_ALL;
}

static backend_retry_t get_backend_retry(void)
{
    backend_retry_t retry;
    portENTER_CRITICAL(&s_backend_state_mux);
    retry = s_backend_retry;
    portEXIT_CRITICAL(&s_backend_state_mux);
    return retry;
}

static backend_retry_t set_backend_retry(backend_retry_t retry)
{
    backend_retry_t previous;
    portENTER_CRITICAL(&s_backend_state_mux);
    previous = s_backend_retry;
    s_backend_retry = retry;
    portEXIT_CRITICAL(&s_backend_state_mux);
    return previous;
}

static backend_retry_t take_backend_retry(void)
{
    backend_retry_t retry;
    portENTER_CRITICAL(&s_backend_state_mux);
    retry = s_backend_retry;
    s_backend_retry = BACKEND_RETRY_NONE;
    portEXIT_CRITICAL(&s_backend_state_mux);
    return retry;
}

static bool backend_busy(void)
{
    devices_vm_snapshot_t status;
    return devices_vm_get_status(&status) && devices_vm_state_busy(status.state);
}

static void erase_partition_by_label(const char *label, esp_partition_type_t type, esp_partition_subtype_t subtype)
{
    const esp_partition_t *partition = esp_partition_find_first(type, subtype, label);
    if (partition) {
        ESP_LOGW(TAG, "Factory reset: erasing %s partition", label);
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_partition_erase_range(partition, 0, partition->size));
    } else {
        ESP_LOGW(TAG, "%s partition not found", label);
    }
}

static void erase_factory_partitions(void)
{
    erase_partition_by_label("esp_secure_cert", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY);
    erase_partition_by_label("fctry", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS);
}

static void set_pending_device_list(matter_device_t *dev_list)
{
    matter_device_t *old_list = NULL;
    portENTER_CRITICAL(&s_pending_device_list_mux);
    old_list = s_pending_device_list;
    s_pending_device_list = dev_list;
    portEXIT_CRITICAL(&s_pending_device_list_mux);
    if (old_list) {
        app_rmaker_free_matter_device_list(old_list);
    }
}

static matter_device_t *take_pending_device_list(void)
{
    matter_device_t *dev_list;
    portENTER_CRITICAL(&s_pending_device_list_mux);
    dev_list = s_pending_device_list;
    s_pending_device_list = NULL;
    portEXIT_CRITICAL(&s_pending_device_list_mux);
    return dev_list;
}

void matter_ctrl_refresh_devices(void)
{
    devices_vm_notify_refresh();
}

static esp_err_t refresh_devices(bool prune_removed)
{
    esp_err_t err = matter_device_discovery_rebuild(take_pending_device_list(), prune_removed);
    devices_vm_notify_refresh();
    return err;
}

void matter_ctrl_on_device_discovery_progress(void)
{
    devices_vm_notify_device_progress();
}

static size_t count_subscribable_devices(bool offline_only)
{
    size_t count = 0;
    matter_device_list_lock();
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->device_type == MATTER_DEVICE_UNKNOWN) {
            continue;
        }
        if (!offline_only || !node->is_online) {
            ++count;
        }
    }
    matter_device_list_unlock();
    return count;
}

static size_t count_unknown_devices(void)
{
    size_t count = 0;
    matter_device_list_lock();
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->device_type == MATTER_DEVICE_UNKNOWN) {
            ++count;
        }
    }
    matter_device_list_unlock();
    return count;
}

static bool any_retry_armed(void)
{
    return get_backend_retry() != BACKEND_RETRY_NONE;
}

static TickType_t retry_wait_ticks(void)
{
    return pdMS_TO_TICKS(get_backend_retry() == BACKEND_RETRY_FETCH ? kFetchRetryMs : kBackendRetryMs);
}

static void arm_fetch_retry(void)
{
    const bool changed = set_backend_retry(BACKEND_RETRY_FETCH) != BACKEND_RETRY_FETCH;
    if (changed && s_backend_task_handle) {
        xTaskNotify(s_backend_task_handle, 0, eSetBits);
    }
}

void matter_ctrl_arm_retries_if_needed(void)
{
    if (get_backend_retry() == BACKEND_RETRY_FETCH) {
        return;
    }
    const size_t offline_count = s_is_provisioned ? count_subscribable_devices(true) : 0;
    const size_t unknown_count = s_is_provisioned ? count_unknown_devices() : 0;
    const backend_retry_t retry = unknown_count > 0 ? BACKEND_RETRY_DISCOVERY :
                                  offline_count > 0 ? BACKEND_RETRY_SUBSCRIBE : BACKEND_RETRY_NONE;
    const bool changed = set_backend_retry(retry) != retry;
    if (changed && retry != BACKEND_RETRY_NONE && s_backend_task_handle) {
        xTaskNotify(s_backend_task_handle, 0, eSetBits);
    }
}

static void shutdown_existing_app_subscriptions(void)
{
    uint64_t node_ids[kMatterDeviceListMaxDevices] = {};
    size_t node_count = 0;

    matter_device_list_lock();
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->device_type == MATTER_DEVICE_UNKNOWN) {
            continue;
        }
        bool exists = false;
        for (size_t i = 0; i < node_count; ++i) {
            if (node_ids[i] == node->node_id) {
                exists = true;
                break;
            }
        }
        if (!exists && node_count < kMatterDeviceListMaxDevices) {
            node_ids[node_count++] = node->node_id;
        }
    }
    matter_device_list_unlock();

    if (node_count == 0) {
        return;
    }
    matter_subscribe_invalidate();

    chip::DeviceLayer::PlatformMgr().LockChipStack();
    for (size_t i = 0; i < node_count; ++i) {
        esp_matter::controller::send_shutdown_subscriptions(node_ids[i]);
    }
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();
}

static bool begin_subscription_refresh(void)
{
    backend_state_t state = get_backend_state();
    if (!backend_state_is_subscribing(state)) {
        state = BACKEND_STATE_SUBSCRIBING;
        set_backend_state(state);
    }
    devices_vm_set_state(DEVICES_VM_STATE_SUBSCRIBING);
    return state == BACKEND_STATE_SUBSCRIBING_ALL;
}

static void finish_subscription_refresh(void)
{
    set_backend_state(BACKEND_STATE_IDLE);
    devices_vm_set_state(DEVICES_VM_STATE_IDLE);
}

static void run_subscription_refresh(void)
{
    const bool force_subscribe_all = begin_subscription_refresh();
    devices_vm_notify_refresh();

    if (force_subscribe_all) {
        shutdown_existing_app_subscriptions();
        vTaskDelay(pdMS_TO_TICKS(kSubscribeShutdownSettleMs));
    }

    matter_subscribe_all(force_subscribe_all);

    finish_subscription_refresh();
    devices_vm_notify_refresh();
}

void matter_ctrl_on_device_discovery_complete(void)
{
    if (s_backend_task_handle) {
        const bool force_subscribe_all = get_backend_state() == BACKEND_STATE_RELOAD_REBUILDING;
        set_backend_state(force_subscribe_all ? BACKEND_STATE_SUBSCRIBING_ALL : BACKEND_STATE_SUBSCRIBING);
        devices_vm_set_state(DEVICES_VM_STATE_SUBSCRIBING);
        xTaskNotify(s_backend_task_handle, BACKEND_WORK_SUBSCRIBE, eSetBits);
    }
    devices_vm_notify_refresh();
}

static void factory_reset_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(250));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_restore());
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_stop());
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_deinit());
    ESP_LOGW(TAG, "Factory reset: erasing whole NVS partition");
    ESP_ERROR_CHECK_WITHOUT_ABORT(nvs_flash_deinit());
    ESP_ERROR_CHECK_WITHOUT_ABORT(nvs_flash_erase());
    erase_factory_partitions();
    esp_restart();
}

void factory_reset(void)
{
    BaseType_t ret = xTaskCreatePinnedToCoreWithCaps(factory_reset_task, "factory_reset", 4096, NULL,
                                                     tskIDLE_PRIORITY + 5, NULL, 1, MALLOC_CAP_SPIRAM);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create factory reset task");
        ESP_ERROR_CHECK_WITHOUT_ABORT(nvs_flash_deinit());
        ESP_ERROR_CHECK_WITHOUT_ABORT(nvs_flash_erase());
        erase_factory_partitions();
        esp_restart();
    }
}

const char *matter_ctrl_get_qr_payload(void)
{
    return s_qr_payload;
}

void matter_ctrl_set_qr_payload(const char *payload)
{
    if (!payload) {
        s_qr_payload[0] = 0;
        return;
    }
    strlcpy(s_qr_payload, payload, sizeof(s_qr_payload));
    devices_vm_notify_loading();
}

void matter_ctrl_set_provisioned(bool provisioned)
{
    s_is_provisioned = provisioned;
    devices_vm_set_provisioned(provisioned);
    devices_vm_notify_refresh();
}

bool matter_ctrl_is_provisioned(void)
{
    return s_is_provisioned;
}

bool matter_ctrl_subscriptions_running(void)
{
    return backend_state_is_subscribing(get_backend_state());
}

void matter_ctrl_on_device_list_update(esp_err_t err)
{
    const backend_state_t previous_state = get_backend_state();
    const bool was_fetching = previous_state == BACKEND_STATE_FETCHING || previous_state == BACKEND_STATE_RELOAD_FETCHING;
    if (err != ESP_OK && !was_fetching) {
        ESP_LOGW(TAG, "Ignoring stale device-list update failure: %s", esp_err_to_name(err));
        return;
    }
    matter_device_catalog_fetch_complete();
    const bool prune_removed = previous_state == BACKEND_STATE_RELOAD_FETCHING;

    matter_device_t *dev_list = NULL;
    if (err == ESP_OK) {
        dev_list = app_rmaker_get_matter_device_list();
        if (!dev_list) {
            err = ESP_ERR_NOT_FOUND;
        }
    }

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Device list update failed: %s", esp_err_to_name(err));
        arm_fetch_retry();
        devices_vm_set_state(prune_removed ? DEVICES_VM_STATE_RELOAD_FAILED : DEVICES_VM_STATE_FETCHING);
        devices_vm_notify_refresh();
        return;
    }
    set_pending_device_list(dev_list);
    set_backend_state(prune_removed ? BACKEND_STATE_RELOAD_REBUILDING : BACKEND_STATE_REBUILDING);
    devices_vm_set_state(DEVICES_VM_STATE_DISCOVERING);
    if (s_backend_task_handle) {
        xTaskNotify(s_backend_task_handle, BACKEND_WORK_REBUILD, eSetBits);
    } else {
        refresh_devices(prune_removed);
    }
}

void matter_ctrl_request_device_list_fetch(void)
{
    devices_vm_request_device_list_fetch();
}

void devices_vm_request_device_list_fetch(void)
{
    set_backend_state(BACKEND_STATE_FETCHING);
    devices_vm_set_state(DEVICES_VM_STATE_FETCHING);
    devices_vm_notify_refresh();
    if (s_backend_task_handle) {
        xTaskNotify(s_backend_task_handle, BACKEND_WORK_FETCH, eSetBits);
    } else {
        set_backend_state(BACKEND_STATE_IDLE);
        devices_vm_set_state(DEVICES_VM_STATE_IDLE);
        devices_vm_notify_refresh();
        ESP_LOGW(TAG, "Device-list fetch requested before refresh task started");
    }
}

void devices_vm_request_reload(void)
{
    if (s_backend_task_handle) {
        xTaskNotify(s_backend_task_handle, BACKEND_WORK_RELOAD, eSetBits);
    } else {
        devices_vm_set_state(DEVICES_VM_STATE_IDLE);
        devices_vm_notify_refresh();
        ESP_LOGW(TAG, "Reload requested before backend task started");
    }
}

static void backend_task(void *pvParameters)
{
    (void)pvParameters;
    while (true) {
        uint32_t work = 0;
        const TickType_t wait_ticks = any_retry_armed() ? retry_wait_ticks() : portMAX_DELAY;
        if (xTaskNotifyWait(0, UINT32_MAX, &work, wait_ticks) != pdTRUE) {
            const backend_retry_t retry = take_backend_retry();
            if (retry == BACKEND_RETRY_NONE) {
                continue;
            }
            if (retry == BACKEND_RETRY_FETCH) {
                ESP_LOGI(TAG, "Retrying Matter controller setup/device-list fetch");
                work = BACKEND_WORK_FETCH;
            } else if (backend_busy()) {
                matter_ctrl_arm_retries_if_needed();
                continue;
            } else {
                const size_t unknown_count = count_unknown_devices();
                const size_t offline_count = count_subscribable_devices(true);
                if (unknown_count > 0) {
                    ESP_LOGI(TAG, "Retrying descriptor discovery for %zu unknown Matter nodes", unknown_count);
                    work = BACKEND_WORK_REBUILD;
                } else if (offline_count > 0) {
                    ESP_LOGI(TAG, "Retrying subscriptions for %zu offline Matter devices", offline_count);
                    work = BACKEND_WORK_SUBSCRIBE;
                } else {
                    matter_ctrl_arm_retries_if_needed();
                    continue;
                }
            }
        }
        if (work == 0) {
            continue;
        }
        if (work & BACKEND_WORK_RELOAD) {
            if (backend_busy()) {
                devices_vm_notify_refresh();
                work &= ~BACKEND_WORK_RELOAD;
            } else {
                set_backend_state(BACKEND_STATE_RELOAD_FETCHING);
                devices_vm_set_state(DEVICES_VM_STATE_FETCHING);
                devices_vm_notify_refresh();
                work &= ~BACKEND_WORK_SUBSCRIBE;
                work |= BACKEND_WORK_FETCH;
            }
        }
        if (work & BACKEND_WORK_FETCH) {
            if (matter_device_catalog_is_fetchable()) {
                matter_device_catalog_fetch();
                devices_vm_notify_refresh();
            } else {
                const bool reload_failed = get_backend_state() == BACKEND_STATE_RELOAD_FETCHING;
                matter_device_catalog_prepare();
                arm_fetch_retry();
                devices_vm_set_state(reload_failed ? DEVICES_VM_STATE_RELOAD_FAILED : DEVICES_VM_STATE_FETCHING);
                devices_vm_notify_refresh();
                ESP_LOGW(TAG, "Device-list fetch postponed; controller setup is not ready");
            }
        }
    if (work & BACKEND_WORK_REBUILD) {
        const backend_state_t state = get_backend_state();
        const bool prune_removed = state == BACKEND_STATE_RELOAD_REBUILDING;
        if (state != BACKEND_STATE_RELOAD_REBUILDING) {
            set_backend_state(BACKEND_STATE_REBUILDING);
        }
        esp_err_t err = refresh_devices(prune_removed);
        if (err != ESP_OK) {
            arm_fetch_retry();
            devices_vm_set_state(prune_removed ? DEVICES_VM_STATE_RELOAD_FAILED : DEVICES_VM_STATE_FETCHING);
            devices_vm_notify_refresh();
        }
    }
        if (work & BACKEND_WORK_SUBSCRIBE) {
            run_subscription_refresh();
        }
    }
}

esp_err_t devices_vm_start(void)
{
    if (s_backend_task_handle) {
        return ESP_OK;
    }
    BaseType_t ret = xTaskCreatePinnedToCoreWithCaps(backend_task, "matter_backend", 8192, NULL, tskIDLE_PRIORITY,
                                                     &s_backend_task_handle, 1, MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(ret == pdPASS, ESP_FAIL, TAG, "Failed to create backend task");
    return ESP_OK;
}

esp_err_t matter_ctrl_refresh_ui_init(void)
{
    return devices_vm_start();
}
