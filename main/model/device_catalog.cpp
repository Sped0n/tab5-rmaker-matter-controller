#include "model/device_catalog.h"

#include "app_matter_ctrl.h"

#include <app_controller.h>
#include <app_rmaker_matter_controller.h>
#include <esp_check.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/timers.h>

static const char *TAG = "matter_catalog";

static constexpr int64_t kDeviceListFetchTimeoutMs = 15000;

static bool s_fetch_in_progress;
static portMUX_TYPE s_fetch_mux = portMUX_INITIALIZER_UNLOCKED;
static TimerHandle_t s_fetch_timeout_timer;

bool matter_device_catalog_is_fetchable(void)
{
    return matter_ctrl_is_provisioned() && app_controller_is_ready();
}

void matter_device_catalog_prepare(void)
{
    if (matter_ctrl_is_provisioned() && app_controller_is_ready()) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(app_rmaker_matter_controller_handle_update());
    }
}

static bool mark_fetch_in_progress(void)
{
    bool started = false;
    portENTER_CRITICAL(&s_fetch_mux);
    if (!s_fetch_in_progress) {
        s_fetch_in_progress = true;
        started = true;
    }
    portEXIT_CRITICAL(&s_fetch_mux);
    if (started && s_fetch_timeout_timer) {
        xTimerStart(s_fetch_timeout_timer, 0);
    }
    return started;
}

static void clear_fetch_in_progress(void)
{
    portENTER_CRITICAL(&s_fetch_mux);
    s_fetch_in_progress = false;
    portEXIT_CRITICAL(&s_fetch_mux);
    if (s_fetch_timeout_timer) {
        xTimerStop(s_fetch_timeout_timer, 0);
    }
}

static bool fetch_in_progress(void)
{
    bool in_progress;
    portENTER_CRITICAL(&s_fetch_mux);
    in_progress = s_fetch_in_progress;
    portEXIT_CRITICAL(&s_fetch_mux);
    return in_progress;
}

static void fetch_timeout_cb(TimerHandle_t timer)
{
    (void)timer;
    if (!fetch_in_progress()) {
        return;
    }
    ESP_LOGW(TAG, "Device-list refresh timed out waiting for completion callback");
    matter_ctrl_on_device_list_update(ESP_ERR_TIMEOUT);
}

void matter_device_catalog_fetch_complete(void)
{
    clear_fetch_in_progress();
}

void matter_device_catalog_fetch(void)
{
    ESP_RETURN_VOID_ON_FALSE(matter_device_catalog_is_fetchable(), TAG, "Device-list refresh requested too early");
    if (!s_fetch_timeout_timer) {
        s_fetch_timeout_timer = xTimerCreate("matter_fetch_to", pdMS_TO_TICKS(kDeviceListFetchTimeoutMs), pdFALSE,
                                             NULL, fetch_timeout_cb);
        ESP_RETURN_VOID_ON_FALSE(s_fetch_timeout_timer, TAG, "Failed to create device-list fetch timeout timer");
    }
    if (!mark_fetch_in_progress()) {
        return;
    }

    BaseType_t ret = xTaskCreate([](void *) {
        esp_err_t err = app_rmaker_update_matter_device_list();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Device-list refresh request failed: %s", esp_err_to_name(err));
            matter_ctrl_on_device_list_update(err);
        }
        vTaskDelete(NULL);
    }, "matter_fetch", 4096, NULL, tskIDLE_PRIORITY + 1, NULL);
    if (ret == pdPASS) {
        return;
    }

    ESP_LOGE(TAG, "Failed to create device-list refresh task");
    matter_ctrl_on_device_list_update(ESP_ERR_NO_MEM);
}
