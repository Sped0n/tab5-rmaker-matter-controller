#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MATTER_CTRL_RVC_START = 0,
    MATTER_CTRL_RVC_PAUSE,
    MATTER_CTRL_RVC_RESUME,
    MATTER_CTRL_RVC_GO_HOME,
} matter_ctrl_rvc_action_t;

void factory_reset(void);
void matter_ctrl_on_device_list_update(esp_err_t err);
void matter_ctrl_refresh_devices(void);
void matter_ctrl_request_device_list_fetch(void);
void matter_ctrl_on_device_discovery_progress(void);
void matter_ctrl_on_device_discovery_complete(void);
void matter_ctrl_arm_retries_if_needed(void);
esp_err_t matter_ctrl_refresh_ui_init(void);
const char *matter_ctrl_get_qr_payload(void);
void matter_ctrl_set_qr_payload(const char *payload);
void matter_ctrl_set_provisioned(bool provisioned);
bool matter_ctrl_is_provisioned(void);
bool matter_ctrl_subscriptions_running(void);

#ifdef __cplusplus
}
#endif
