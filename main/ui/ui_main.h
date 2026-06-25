#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_MATTER_EVT_LOADING,
    UI_MATTER_EVT_WIFI_CONNECTING,
    UI_MATTER_EVT_PROVISIONING,
    UI_MATTER_EVT_START_COMMISSION,
    UI_MATTER_EVT_COMMISSIONCOMPLETE,
    UI_MATTER_EVT_FAILED_COMMISSION,
    UI_MATTER_EVT_REFRESH,
} ui_matter_state_t;

esp_err_t ui_main_start(void);
void ui_main_set_wifi(bool connected);
void ui_matter_config_update_cb(ui_matter_state_t state);
void ui_matter_reload_request_cb(void);
void ui_matter_device_progress_update_cb(void);
void ui_matter_device_render_retry_cb(void);
void ui_matter_show_lock_banner(const char *name, const char *state);
void ui_status_battery_update_request_cb(void);

#ifdef __cplusplus
}
#endif
