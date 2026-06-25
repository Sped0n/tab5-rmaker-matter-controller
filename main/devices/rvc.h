#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app_matter_ctrl.h"
#include "model/device_registry.h"

#define RVC_MAX_CLEAN_MODES 6
#define RVC_MAX_MODE_TAGS 4
#define RVC_MODE_LABEL_LEN 65
#define RVC_STATE_LABEL_LEN 65

typedef struct {
    uint8_t mode;
    uint8_t tag_count;
    uint16_t tags[RVC_MAX_MODE_TAGS];
    char label[RVC_MODE_LABEL_LEN];
} rvc_clean_mode_t;

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t matter_rvc_send_action(uint64_t node_id, uint16_t endpoint_id, matter_ctrl_rvc_action_t action);
bool matter_rvc_can_send_action(uint64_t node_id, uint16_t endpoint_id, matter_ctrl_rvc_action_t action);
esp_err_t matter_rvc_set_clean_mode(uint64_t node_id, uint16_t endpoint_id, uint8_t mode);
const char *matter_rvc_operational_state_name(unsigned state);
void matter_rvc_format_operational_state(uint64_t node_id, uint16_t endpoint_id, uint8_t state, char *out,
                                         size_t out_len);
size_t matter_rvc_copy_clean_modes(uint64_t node_id, uint16_t endpoint_id, rvc_clean_mode_t *out,
                                   size_t max_count);

#ifdef __cplusplus
}
#endif
