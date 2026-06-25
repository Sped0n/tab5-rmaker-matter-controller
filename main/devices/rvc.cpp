#include "devices/rvc.h"

#include "model/device_registry.h"
#include "viewmodel/devices_view_model.h"

#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_matter_controller_cluster_command.h>
#include <esp_timer.h>

#include <app/data-model/Decode.h>
#include <clusters/RvcCleanMode/Attributes.h>
#include <clusters/RvcOperationalState/Attributes.h>
#include <clusters/RvcRunMode/Attributes.h>
#include <clusters/RvcRunMode/Enums.h>
#include <lib/core/CHIPConfig.h>
#include <platform/PlatformManager.h>
#include <sdkconfig.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "matter_rvc";

static constexpr uint32_t kRvcRunModeCluster = 0x0054;
static constexpr uint32_t kRvcCleanModeCluster = 0x0055;
static constexpr uint32_t kRvcOperationalStateCluster = 0x0061;
static constexpr uint32_t kSupportedModesAttribute = 0x0000;
static constexpr uint32_t kCurrentModeAttribute = 0x0001;
static constexpr uint32_t kOperationalStateListAttribute = 0x0003;
static constexpr uint32_t kOperationalStateAttribute = 0x0004;
static constexpr uint32_t kChangeToModeCommand = 0x0000;
static constexpr uint32_t kPauseCommand = 0x0000;
static constexpr uint32_t kResumeCommand = 0x0003;
static constexpr uint32_t kGoHomeCommand = 0x0080;
static constexpr uint8_t kOperationalStateStopped = 0x00;
static constexpr uint8_t kOperationalStateRunning = 0x01;
static constexpr uint8_t kOperationalStatePaused = 0x02;
static constexpr uint8_t kOperationalStateSeekingCharger = 0x40;
static constexpr uint8_t kOperationalStateCharging = 0x41;
static constexpr uint8_t kOperationalStateDocked = 0x42;
static constexpr uint8_t kOperationalStateEmptyingBin = 0x43;
static constexpr uint8_t kOperationalStateCleaningMop = 0x44;
static constexpr uint8_t kOperationalStateFillingTank = 0x45;
static constexpr uint8_t kOperationalStateUpdatingMaps = 0x46;
static constexpr uint8_t kManufacturerStateMin = 0x80;
static constexpr uint8_t kManufacturerStateMax = 0xBF;
static constexpr size_t kMaxVendorStateLabels = 16;
static constexpr size_t kMatterControllerMaxActiveDevices = CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES;
static constexpr size_t kMatterMaxExchangeContexts = CONFIG_MAX_EXCHANGE_CONTEXTS;
static constexpr size_t kRvcModeCacheSize = kMatterControllerMaxActiveDevices < kMatterMaxExchangeContexts
                                            ? kMatterControllerMaxActiveDevices
                                            : kMatterMaxExchangeContexts;

typedef struct {
    uint8_t state;
    char label[RVC_STATE_LABEL_LEN];
} rvc_vendor_state_label_t;

typedef struct {
    bool used;
    uint64_t node_id;
    uint16_t endpoint_id;
    size_t vendor_label_count;
    rvc_vendor_state_label_t vendor_labels[kMaxVendorStateLabels];
    size_t clean_mode_count;
    rvc_clean_mode_t clean_modes[RVC_MAX_CLEAN_MODES];
} rvc_cache_t;

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    uint32_t cluster_id;
    uint32_t command_id;
    char payload[32];
} rvc_command_t;

static rvc_cache_t *s_rvc_cache;
static bool s_rvc_cache_alloc_failed_logged;

static bool ensure_rvc_cache(void)
{
    if (s_rvc_cache) {
        return true;
    }
    s_rvc_cache = (rvc_cache_t *)heap_caps_calloc(kRvcModeCacheSize, sizeof(rvc_cache_t),
                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_rvc_cache && !s_rvc_cache_alloc_failed_logged) {
        ESP_LOGE(TAG, "Failed to allocate RVC cache in PSRAM");
        s_rvc_cache_alloc_failed_logged = true;
    }
    return s_rvc_cache != NULL;
}

const char *matter_rvc_operational_state_name(unsigned state)
{
    if (state >= kManufacturerStateMin && state <= kManufacturerStateMax) {
        return "Vendor state";
    }
    switch (state) {
    case kOperationalStateStopped:
        return "Stopped";
    case kOperationalStateRunning:
        return "Running";
    case kOperationalStatePaused:
        return "Paused";
    case 0x03:
        return "Error";
    case kOperationalStateSeekingCharger:
        return "Seeking Charger";
    case kOperationalStateCharging:
        return "Charging";
    case kOperationalStateDocked:
        return "Docked";
    case kOperationalStateEmptyingBin:
        return "Emptying Bin";
    case kOperationalStateCleaningMop:
        return "Cleaning Mop";
    case kOperationalStateFillingTank:
        return "Filling Tank";
    case kOperationalStateUpdatingMaps:
        return "Updating Maps";
    default:
        return "Unknown";
    }
}

static bool operational_state_allows_action(uint8_t state, matter_ctrl_rvc_action_t action)
{
    switch (action) {
    case MATTER_CTRL_RVC_START:
        return state == kOperationalStateStopped || state == kOperationalStateCharging ||
               state == kOperationalStateDocked;
    case MATTER_CTRL_RVC_PAUSE:
        return state == kOperationalStateRunning || state == kOperationalStateCleaningMop;
    case MATTER_CTRL_RVC_RESUME:
        return state == kOperationalStatePaused;
    case MATTER_CTRL_RVC_GO_HOME:
        return state == kOperationalStateStopped || state == kOperationalStateRunning ||
               state == kOperationalStatePaused;
    default:
        return false;
    }
}

static rvc_cache_t *find_rvc_cache_locked(uint64_t node_id, uint16_t endpoint_id, bool allocate)
{
    if (!ensure_rvc_cache()) {
        return NULL;
    }
    rvc_cache_t *empty = NULL;
    for (size_t i = 0; i < kRvcModeCacheSize; ++i) {
        if (s_rvc_cache[i].used && s_rvc_cache[i].node_id == node_id && s_rvc_cache[i].endpoint_id == endpoint_id) {
            return &s_rvc_cache[i];
        }
        if (!s_rvc_cache[i].used && !empty) {
            empty = &s_rvc_cache[i];
        }
    }
    if (!allocate || !empty) {
        return NULL;
    }
    empty->used = true;
    empty->node_id = node_id;
    empty->endpoint_id = endpoint_id;
    return empty;
}

static rvc_cache_t *find_existing_rvc_cache_locked(uint64_t node_id, uint16_t endpoint_id)
{
    if (!s_rvc_cache) {
        return NULL;
    }
    for (size_t i = 0; i < kRvcModeCacheSize; ++i) {
        if (s_rvc_cache[i].used && s_rvc_cache[i].node_id == node_id && s_rvc_cache[i].endpoint_id == endpoint_id) {
            return &s_rvc_cache[i];
        }
    }
    return NULL;
}

static bool is_manufacturer_state(uint8_t state)
{
    return state >= kManufacturerStateMin && state <= kManufacturerStateMax;
}

static void copy_label(char *dst, size_t dst_len, chip::CharSpan label, const char *fallback)
{
    if (dst_len == 0) {
        return;
    }
    size_t len = label.size() < dst_len - 1 ? label.size() : dst_len - 1;
    if (len > 0 && label.data()) {
        memcpy(dst, label.data(), len);
        dst[len] = '\0';
        return;
    }
    snprintf(dst, dst_len, "%s", fallback ? fallback : "");
}

static void copy_mode_label(char *dst, size_t dst_len, chip::CharSpan label, uint8_t mode)
{
    char fallback[16];
    snprintf(fallback, sizeof(fallback), "Mode %u", mode);
    copy_label(dst, dst_len, label, fallback);
}

static bool cache_vendor_state_label_locked(uint64_t node_id, uint16_t endpoint_id, uint8_t state, chip::CharSpan label)
{
    if (!is_manufacturer_state(state)) {
        return false;
    }
    rvc_cache_t *cache = find_rvc_cache_locked(node_id, endpoint_id, true);
    if (!cache) {
        return false;
    }
    char text[RVC_STATE_LABEL_LEN];
    char fallback[16];
    snprintf(fallback, sizeof(fallback), "State 0x%02X", state);
    copy_label(text, sizeof(text), label, fallback);
    for (size_t i = 0; i < cache->vendor_label_count; ++i) {
        if (cache->vendor_labels[i].state == state) {
            if (strcmp(cache->vendor_labels[i].label, text) == 0) {
                return false;
            }
            strlcpy(cache->vendor_labels[i].label, text, sizeof(cache->vendor_labels[i].label));
            return true;
        }
    }
    if (cache->vendor_label_count >= kMaxVendorStateLabels) {
        return false;
    }
    cache->vendor_labels[cache->vendor_label_count].state = state;
    strlcpy(cache->vendor_labels[cache->vendor_label_count].label, text,
            sizeof(cache->vendor_labels[cache->vendor_label_count].label));
    ++cache->vendor_label_count;
    return true;
}

static bool get_cached_vendor_state_label_locked(uint64_t node_id, uint16_t endpoint_id, uint8_t state, char *out,
                                                 size_t out_len)
{
    rvc_cache_t *cache = find_existing_rvc_cache_locked(node_id, endpoint_id);
    if (!cache || !out || out_len == 0) {
        return false;
    }
    for (size_t i = 0; i < cache->vendor_label_count; ++i) {
        if (cache->vendor_labels[i].state == state) {
            strlcpy(out, cache->vendor_labels[i].label, out_len);
            return true;
        }
    }
    return false;
}

void matter_rvc_format_operational_state(uint64_t node_id, uint16_t endpoint_id, uint8_t state, char *out,
                                         size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    if (is_manufacturer_state(state)) {
        if (matter_device_list_try_lock()) {
            const bool found = get_cached_vendor_state_label_locked(node_id, endpoint_id, state, out, out_len);
            matter_device_list_unlock();
            if (found) {
                return;
            }
        }
        snprintf(out, out_len, "State 0x%02X", state);
        return;
    }
    snprintf(out, out_len, "%s", matter_rvc_operational_state_name(state));
}

size_t matter_rvc_copy_clean_modes(uint64_t node_id, uint16_t endpoint_id, rvc_clean_mode_t *out,
                                   size_t max_count)
{
    if (!out || max_count == 0 || !matter_device_list_try_lock()) {
        return 0;
    }
    rvc_cache_t *cache = find_existing_rvc_cache_locked(node_id, endpoint_id);
    size_t count = 0;
    if (cache) {
        count = cache->clean_mode_count < max_count ? cache->clean_mode_count : max_count;
    }
    if (count > 0) {
        memcpy(out, cache->clean_modes, count * sizeof(out[0]));
    }
    matter_device_list_unlock();
    return count;
}

static void on_supported_modes(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                               chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kRvcRunModeCluster || path.mAttributeId != kSupportedModesAttribute) {
        return;
    }

    chip::app::Clusters::RvcRunMode::Attributes::SupportedModes::TypeInfo::DecodableType modes;
    CHIP_ERROR err = chip::app::DataModel::Decode(*data, modes);
    if (err != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Decode SupportedModes failed: %s", chip::ErrorStr(err));
        return;
    }

    uint8_t cleaning_mode = MATTER_RVC_MODE_UNKNOWN;
    auto mode_it = modes.begin();
    while (mode_it.Next()) {
        const auto &mode = mode_it.GetValue();
        auto tag_it = mode.modeTags.begin();
        while (tag_it.Next()) {
            const auto &tag = tag_it.GetValue();
            if (tag.value == static_cast<uint16_t>(chip::app::Clusters::RvcRunMode::ModeTag::kCleaning) &&
                    cleaning_mode == MATTER_RVC_MODE_UNKNOWN) {
                cleaning_mode = mode.mode;
            }
        }
    }
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node && node->device_type == MATTER_DEVICE_RVC) {
        if (node->state.rvc.start_mode != cleaning_mode) {
            node->state.rvc.start_mode = cleaning_mode;
            changed = true;
        }
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}

static void on_clean_supported_modes(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                                     chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kRvcCleanModeCluster || path.mAttributeId != kSupportedModesAttribute) {
        return;
    }

    chip::app::Clusters::RvcCleanMode::Attributes::SupportedModes::TypeInfo::DecodableType modes;
    CHIP_ERROR err = chip::app::DataModel::Decode(*data, modes);
    if (err != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Decode Clean SupportedModes failed: %s", chip::ErrorStr(err));
        return;
    }

    rvc_clean_mode_t clean_modes[RVC_MAX_CLEAN_MODES] = {};
    size_t count = 0;
    auto mode_it = modes.begin();
    while (mode_it.Next() && count < RVC_MAX_CLEAN_MODES) {
        const auto &mode = mode_it.GetValue();
        clean_modes[count].mode = mode.mode;
        copy_mode_label(clean_modes[count].label, sizeof(clean_modes[count].label), mode.label, mode.mode);
        auto tag_it = mode.modeTags.begin();
        while (tag_it.Next()) {
            if (clean_modes[count].tag_count < RVC_MAX_MODE_TAGS) {
                clean_modes[count].tags[clean_modes[count].tag_count++] = tag_it.GetValue().value;
            }
        }
        if (tag_it.GetStatus() != CHIP_NO_ERROR) {
            ESP_LOGW(TAG, "Iterate Clean ModeTags failed for mode=%u: %s", mode.mode,
                     chip::ErrorStr(tag_it.GetStatus()));
        }
        ++count;
    }
    if (mode_it.GetStatus() != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Iterate Clean SupportedModes failed: %s", chip::ErrorStr(mode_it.GetStatus()));
    }

    bool changed = false;
    matter_device_list_lock();
    rvc_cache_t *cache = find_rvc_cache_locked(remote_node_id, path.mEndpointId, true);
    if (cache) {
        if (cache->clean_mode_count != count || memcmp(cache->clean_modes, clean_modes, sizeof(clean_modes)) != 0) {
            cache->clean_mode_count = count;
            memcpy(cache->clean_modes, clean_modes, sizeof(cache->clean_modes));
            changed = true;
        }
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}

static void on_operational_state_list(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                                      chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kRvcOperationalStateCluster || path.mAttributeId != kOperationalStateListAttribute) {
        return;
    }

    chip::app::Clusters::RvcOperationalState::Attributes::OperationalStateList::TypeInfo::DecodableType states;
    CHIP_ERROR err = chip::app::DataModel::Decode(*data, states);
    if (err != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Decode OperationalStateList failed: %s", chip::ErrorStr(err));
        return;
    }

    bool changed = false;
    matter_device_list_lock();
    auto state_it = states.begin();
    while (state_it.Next()) {
        const auto &state = state_it.GetValue();
        if (!is_manufacturer_state(state.operationalStateID) || !state.operationalStateLabel.HasValue()) {
            continue;
        }
        changed = cache_vendor_state_label_locked(remote_node_id, path.mEndpointId, state.operationalStateID,
                                                  state.operationalStateLabel.Value()) || changed;
    }
    if (state_it.GetStatus() != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Iterate OperationalStateList failed: %s", chip::ErrorStr(state_it.GetStatus()));
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}

static void on_run_mode(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                        chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kRvcRunModeCluster || path.mAttributeId != kCurrentModeAttribute) {
        return;
    }
    uint8_t mode = 0xFF;
    if (chip::app::DataModel::Decode(*data, mode) != CHIP_NO_ERROR) {
        return;
    }
    (void)mode;
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node) {
        if (!node->is_online) {
            node->is_online = true;
            ++matter_device_list.online_num;
            changed = true;
        }
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}

static void on_clean_mode(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                          chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kRvcCleanModeCluster || path.mAttributeId != kCurrentModeAttribute) {
        return;
    }
    uint8_t mode = 0xFF;
    if (chip::app::DataModel::Decode(*data, mode) != CHIP_NO_ERROR) {
        return;
    }
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node) {
        if (!node->is_online) {
            node->is_online = true;
            ++matter_device_list.online_num;
            changed = true;
        }
        if (node->state.rvc.clean_mode != mode) {
            node->state.rvc.clean_mode = mode;
            changed = true;
        }
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}

static void on_operational_state(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                                 chip::TLV::TLVReader *data)
{
    if (!data || path.mClusterId != kRvcOperationalStateCluster || path.mAttributeId != kOperationalStateAttribute) {
        return;
    }
    uint8_t state = 0xFF;
    if (chip::app::DataModel::Decode(*data, state) != CHIP_NO_ERROR) {
        return;
    }
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(remote_node_id, path.mEndpointId);
    if (node) {
        if (!node->is_online) {
            node->is_online = true;
            ++matter_device_list.online_num;
            changed = true;
        }
        if (node->state.rvc.operational_state != state) {
            node->state.rvc.operational_state = state;
            node->state.rvc.changed_at_ms = (uint32_t)(esp_timer_get_time() / 1000);
            if (node->state.rvc.changed_at_ms == 0) {
                node->state.rvc.changed_at_ms = 1;
            }
            changed = true;
        }
    }
    matter_device_list_unlock();
    if (changed) {
        devices_vm_notify_refresh();
    }
}

void matter_rvc_on_report(uint64_t remote_node_id, const chip::app::ConcreteDataAttributePath &path,
                          chip::TLV::TLVReader *data)
{
    if (path.mClusterId == kRvcRunModeCluster && path.mAttributeId == kSupportedModesAttribute) {
        on_supported_modes(remote_node_id, path, data);
    } else if (path.mClusterId == kRvcCleanModeCluster && path.mAttributeId == kSupportedModesAttribute) {
        on_clean_supported_modes(remote_node_id, path, data);
    } else if (path.mClusterId == kRvcRunModeCluster && path.mAttributeId == kCurrentModeAttribute) {
        on_run_mode(remote_node_id, path, data);
    } else if (path.mClusterId == kRvcCleanModeCluster && path.mAttributeId == kCurrentModeAttribute) {
        on_clean_mode(remote_node_id, path, data);
    } else if (path.mClusterId == kRvcOperationalStateCluster && path.mAttributeId == kOperationalStateListAttribute) {
        on_operational_state_list(remote_node_id, path, data);
    } else if (path.mClusterId == kRvcOperationalStateCluster && path.mAttributeId == kOperationalStateAttribute) {
        on_operational_state(remote_node_id, path, data);
    }
}

static void command_work(intptr_t arg)
{
    rvc_command_t *action = (rvc_command_t *)arg;
    if (!action) {
        return;
    }
    auto on_success = [](void *, const chip::app::ConcreteCommandPath &, const chip::app::StatusIB & status,
    chip::TLV::TLVReader *) {
        if (!status.IsSuccess()) {
            ESP_LOGW(TAG, "RVC command returned failure");
        }
    };
    auto on_error = [](void *, CHIP_ERROR error) {
        ESP_LOGW(TAG, "RVC command failed: %s", chip::ErrorStr(error));
    };
    auto *cmd = chip::Platform::New<esp_matter::controller::cluster_command>(
                    action->node_id, action->endpoint_id, action->cluster_id, action->command_id,
                    action->payload[0] ? action->payload : nullptr, chip::NullOptional, on_success, on_error);
    if (cmd) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(cmd->send_command());
    }
    free(action);
}

esp_err_t matter_rvc_send_action(uint64_t node_id, uint16_t endpoint_id, matter_ctrl_rvc_action_t action)
{
    ESP_RETURN_ON_FALSE(matter_rvc_can_send_action(node_id, endpoint_id, action), ESP_ERR_INVALID_STATE, TAG,
                        "RVC action is not available in current state");

    uint32_t cluster_id = kRvcOperationalStateCluster;
    uint32_t command_id = kGoHomeCommand;
    uint8_t mode = 0;
    bool needs_mode = false;

    if (action == MATTER_CTRL_RVC_START) {
        if (!matter_device_list_try_lock()) {
            return ESP_ERR_TIMEOUT;
        }
        matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
        if (!node || node->device_type != MATTER_DEVICE_RVC || node->state.rvc.start_mode == MATTER_RVC_MODE_UNKNOWN) {
            matter_device_list_unlock();
            ESP_LOGW(TAG, "No RVC cleaning mode cached yet");
            return ESP_ERR_INVALID_STATE;
        }
        mode = node->state.rvc.start_mode;
        needs_mode = true;
        matter_device_list_unlock();
    } else if (action == MATTER_CTRL_RVC_PAUSE) {
        command_id = kPauseCommand;
    } else if (action == MATTER_CTRL_RVC_RESUME) {
        command_id = kResumeCommand;
    } else if (action == MATTER_CTRL_RVC_GO_HOME) {
        command_id = kGoHomeCommand;
    }

    rvc_command_t *arg = (rvc_command_t *)calloc(1, sizeof(rvc_command_t));
    ESP_RETURN_ON_FALSE(arg, ESP_ERR_NO_MEM, TAG, "alloc action failed");
    arg->node_id = node_id;
    arg->endpoint_id = endpoint_id;
    if (needs_mode) {
        arg->cluster_id = kRvcRunModeCluster;
        arg->command_id = kChangeToModeCommand;
        snprintf(arg->payload, sizeof(arg->payload), "{\"0:U8\": %u}", mode);
    } else {
        arg->cluster_id = cluster_id;
        arg->command_id = command_id;
        snprintf(arg->payload, sizeof(arg->payload), "{}");
    }
    CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(command_work, (intptr_t)arg);
    if (err != CHIP_NO_ERROR) {
        free(arg);
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool matter_rvc_can_send_action(uint64_t node_id, uint16_t endpoint_id, matter_ctrl_rvc_action_t action)
{
    bool available = false;
    if (!matter_device_list_try_lock()) {
        return false;
    }
    matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
    if (node && node->is_online && node->device_type == MATTER_DEVICE_RVC &&
            operational_state_allows_action(node->state.rvc.operational_state, action)) {
        if (action == MATTER_CTRL_RVC_START) {
            available = node->state.rvc.start_mode != MATTER_RVC_MODE_UNKNOWN;
        } else if (action == MATTER_CTRL_RVC_PAUSE || action == MATTER_CTRL_RVC_RESUME ||
                   action == MATTER_CTRL_RVC_GO_HOME) {
            available = true;
        }
    }
    matter_device_list_unlock();
    return available;
}

esp_err_t matter_rvc_set_clean_mode(uint64_t node_id, uint16_t endpoint_id, uint8_t mode)
{
    rvc_command_t *arg = (rvc_command_t *)calloc(1, sizeof(rvc_command_t));
    ESP_RETURN_ON_FALSE(arg, ESP_ERR_NO_MEM, TAG, "alloc clean-mode command failed");
    arg->node_id = node_id;
    arg->endpoint_id = endpoint_id;
    arg->cluster_id = kRvcCleanModeCluster;
    arg->command_id = kChangeToModeCommand;
    snprintf(arg->payload, sizeof(arg->payload), "{\"0:U8\": %u}", mode);

    bool changed = false;
    if (matter_device_list_try_lock()) {
        matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
        if (node && node->device_type == MATTER_DEVICE_RVC && node->state.rvc.clean_mode != mode) {
            node->state.rvc.clean_mode = mode;
            changed = true;
        }
        matter_device_list_unlock();
    }
    if (changed) {
        devices_vm_notify_refresh();
    }

    CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(command_work, (intptr_t)arg);
    if (err != CHIP_NO_ERROR) {
        free(arg);
        return ESP_FAIL;
    }
    return ESP_OK;
}
