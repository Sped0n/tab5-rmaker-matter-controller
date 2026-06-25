/* Matter endpoint cache used by the LVGL UI. */

#include "model/device_registry.h"
#include "model/device_types.h"

#include <esp_check.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <lib/core/CHIPConfig.h>
#include <sdkconfig.h>

#include <stdlib.h>
#include <string.h>

static const char *TAG = "matter_device_list";
static SemaphoreHandle_t s_device_list_mutex;
static portMUX_TYPE s_device_list_mutex_mux = portMUX_INITIALIZER_UNLOCKED;

static constexpr uint16_t kRootEndpoint = 0;
static constexpr size_t kMatterDeviceListMaxDevices = CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES <
                                                      CONFIG_MAX_EXCHANGE_CONTEXTS
                                                      ? CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES
                                                      : CONFIG_MAX_EXCHANGE_CONTEXTS;

matter_device_list_state_t matter_device_list = {0};

static void init_sensor_state(matter_sensor_state_t *sensor)
{
    memset(sensor, 0, sizeof(*sensor));
    for (size_t i = 0; i < MATTER_SENSOR_KIND_COUNT; ++i) {
        sensor->endpoint_ids[i] = MATTER_SENSOR_INVALID_ENDPOINT;
    }
    sensor->focus_kind = MATTER_SENSOR_KIND_UNKNOWN;
}

static const char *device_name_for(matter_device_type_t type)
{
    switch (type) {
    case MATTER_DEVICE_LIGHT:
        return "Light";
    case MATTER_DEVICE_SWITCH:
        return "Switch";
    case MATTER_DEVICE_RVC:
        return "Vacuum";
    case MATTER_DEVICE_DOOR_LOCK:
        return "Door Lock";
    case MATTER_DEVICE_SENSOR:
        return "Sensor";
    default:
        return "Device";
    }
}

static SemaphoreHandle_t get_device_list_mutex(void)
{
    if (!s_device_list_mutex) {
        SemaphoreHandle_t mutex = xSemaphoreCreateRecursiveMutex();
        if (!mutex) {
            return NULL;
        }
        portENTER_CRITICAL(&s_device_list_mutex_mux);
        if (!s_device_list_mutex) {
            s_device_list_mutex = mutex;
            mutex = NULL;
        }
        portEXIT_CRITICAL(&s_device_list_mutex_mux);
        if (mutex) {
            vSemaphoreDelete(mutex);
        }
    }
    return s_device_list_mutex;
}

void matter_device_list_lock(void)
{
    SemaphoreHandle_t mutex = get_device_list_mutex();
    ESP_RETURN_VOID_ON_FALSE(mutex, TAG, "Failed to create device-list mutex");
    xSemaphoreTakeRecursive(mutex, portMAX_DELAY);
}

bool matter_device_list_try_lock(void)
{
    SemaphoreHandle_t mutex = get_device_list_mutex();
    if (!mutex) {
        ESP_LOGE(TAG, "Failed to create device-list mutex");
        return false;
    }
    return xSemaphoreTakeRecursive(mutex, 0) == pdTRUE;
}

void matter_device_list_unlock(void)
{
    xSemaphoreGiveRecursive(s_device_list_mutex);
}

matter_device_list_node_t *matter_device_list_find_locked(uint64_t node_id, uint16_t endpoint_id)
{
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->node_id != node_id) {
            continue;
        }
        if (node->endpoint_id == endpoint_id) {
            return node;
        }
        if (node->device_type == MATTER_DEVICE_SENSOR) {
            for (size_t i = 0; i < MATTER_SENSOR_KIND_COUNT; ++i) {
                const matter_sensor_kind_t kind = (matter_sensor_kind_t)i;
                if (matter_sensor_present(&node->state.sensor, kind) &&
                        matter_sensor_endpoint(&node->state.sensor, kind) == endpoint_id) {
                    return node;
                }
            }
        }
    }
    return NULL;
}

bool matter_device_list_set_online(uint64_t node_id, uint16_t endpoint_id, bool online)
{
    bool changed = false;
    matter_device_list_lock();
    matter_device_list_node_t *node = matter_device_list_find_locked(node_id, endpoint_id);
    if (node && node->is_online != online) {
        node->is_online = online;
        if (online) {
            ++matter_device_list.online_num;
        } else if (matter_device_list.online_num > 0) {
            --matter_device_list.online_num;
        }
        changed = true;
    }
    matter_device_list_unlock();
    return changed;
}

static matter_device_list_node_t *find_sensor_node_locked(uint64_t node_id)
{
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->node_id == node_id && node->device_type == MATTER_DEVICE_SENSOR) {
            return node;
        }
    }
    return NULL;
}

static matter_device_list_node_t *find_unknown_node_locked(uint64_t node_id)
{
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->node_id == node_id && node->device_type == MATTER_DEVICE_UNKNOWN) {
            return node;
        }
    }
    return NULL;
}

static bool node_exists_locked(uint64_t node_id)
{
    for (matter_device_list_node_t *node = matter_device_list.dev_list; node; node = node->next) {
        if (node->node_id == node_id) {
            return true;
        }
    }
    return false;
}

static void append_node_locked(matter_device_list_node_t *entry)
{
    matter_device_list_node_t **tail = &matter_device_list.dev_list;
    while (*tail) {
        tail = &(*tail)->next;
    }
    *tail = entry;
    ++matter_device_list.device_num;
}

void matter_device_list_mark_node_offline_locked(matter_device_list_node_t *node)
{
    if (!node) {
        return;
    }
    node->is_online = false;
    if (node->device_type == MATTER_DEVICE_SENSOR) {
        node->state.sensor.online_mask = 0;
    }
}

void matter_device_list_clear_unknown_locked(void)
{
    matter_device_list_node_t **link = &matter_device_list.dev_list;
    while (*link) {
        matter_device_list_node_t *node = *link;
        if (node->device_type != MATTER_DEVICE_UNKNOWN) {
            link = &node->next;
            continue;
        }
        *link = node->next;
        if (node->is_online && matter_device_list.online_num > 0) {
            --matter_device_list.online_num;
        }
        if (matter_device_list.device_num > 0) {
            --matter_device_list.device_num;
        }
        free(node);
    }
}

void matter_device_list_prune_removed_locked(const matter_discovery_node_t *nodes, size_t count)
{
    matter_device_list_node_t **link = &matter_device_list.dev_list;
    while (*link) {
        matter_device_list_node_t *node = *link;
        bool still_present = false;
        for (size_t i = 0; i < count; ++i) {
            if (nodes[i].node_id == node->node_id) {
                still_present = true;
                break;
            }
        }
        if (still_present) {
            link = &node->next;
            continue;
        }
        *link = node->next;
        if (node->is_online && matter_device_list.online_num > 0) {
            --matter_device_list.online_num;
        }
        if (matter_device_list.device_num > 0) {
            --matter_device_list.device_num;
        }
        free(node);
    }
}

void matter_device_list_add_rainmaker_placeholders_locked(const matter_discovery_node_t *nodes, size_t count)
{
    for (size_t i = 0; i < count && matter_device_list.device_num < kMatterDeviceListMaxDevices; ++i) {
        if (!nodes[i].has_rainmaker_endpoints || node_exists_locked(nodes[i].node_id)) {
            continue;
        }
        matter_device_list_node_t *entry = (matter_device_list_node_t *)calloc(1, sizeof(matter_device_list_node_t));
        if (!entry) {
            continue;
        }
        entry->node_id = nodes[i].node_id;
        entry->endpoint_id = kRootEndpoint;
        entry->device_type = MATTER_DEVICE_UNKNOWN;
        snprintf(entry->name, sizeof(entry->name), "%s", nodes[i].name[0] ? nodes[i].name : "Matter device");
        append_node_locked(entry);
    }
}

static bool add_discovered_sensor_kind(uint64_t node_id, uint16_t endpoint_id, uint32_t device_type_id,
                                       uint32_t cluster_id, matter_sensor_kind_t kind, const char *rainmaker_name)
{
    (void)cluster_id;
    if (endpoint_id == kRootEndpoint || kind == MATTER_SENSOR_KIND_UNKNOWN) {
        return false;
    }

    bool added_kind = false;
    matter_device_list_lock();
    matter_device_list_node_t *entry = find_sensor_node_locked(node_id);
    if (!entry) {
        entry = find_unknown_node_locked(node_id);
        if (entry) {
            matter_device_list_node_t *next = entry->next;
            char name[sizeof(entry->name)] = {0};
            strlcpy(name, entry->name, sizeof(name));
            memset(entry, 0, sizeof(*entry));
            entry->next = next;
            entry->node_id = node_id;
            entry->endpoint_id = endpoint_id;
            entry->device_type_id = device_type_id;
            entry->device_type = MATTER_DEVICE_SENSOR;
            init_sensor_state(&entry->state.sensor);
            snprintf(entry->name, sizeof(entry->name), "%s", name[0] ? name : "Sensor");
        } else if (matter_device_list.device_num < kMatterDeviceListMaxDevices) {
            entry = (matter_device_list_node_t *)calloc(1, sizeof(matter_device_list_node_t));
            if (entry) {
                entry->node_id = node_id;
                entry->endpoint_id = endpoint_id;
                entry->device_type_id = device_type_id;
                entry->device_type = MATTER_DEVICE_SENSOR;
                init_sensor_state(&entry->state.sensor);
                snprintf(entry->name, sizeof(entry->name), "%s",
                         rainmaker_name && rainmaker_name[0] ? rainmaker_name : "Sensor");
                append_node_locked(entry);
            }
        }
    }
    if (entry && entry->device_type == MATTER_DEVICE_SENSOR && kind < MATTER_SENSOR_KIND_COUNT) {
        if (device_type_id != 0 && entry->device_type_id == 0) {
            entry->device_type_id = device_type_id;
        }
        if (!matter_sensor_present(&entry->state.sensor, kind) ||
                matter_sensor_endpoint(&entry->state.sensor, kind) != endpoint_id) {
            if (matter_sensor_present(&entry->state.sensor, kind) &&
                    entry->endpoint_id == matter_sensor_endpoint(&entry->state.sensor, kind)) {
                entry->endpoint_id = endpoint_id;
            }
            matter_sensor_set_endpoint(&entry->state.sensor, kind, endpoint_id);
            matter_sensor_set_online(&entry->state.sensor, kind, false);
            if (entry->state.sensor.focus_kind == MATTER_SENSOR_KIND_UNKNOWN) {
                entry->state.sensor.focus_kind = kind;
            }
            added_kind = true;
        }
    }
    matter_device_list_unlock();

    return added_kind;
}

static bool add_discovered_sensor_endpoint(uint64_t node_id, uint16_t endpoint_id, uint32_t device_type_id,
                                           matter_sensor_kind_t kind, const char *rainmaker_name)
{
    return add_discovered_sensor_kind(node_id, endpoint_id, device_type_id, 0, kind, rainmaker_name);
}

bool matter_device_list_add_discovered_sensor_cluster(uint64_t node_id, uint16_t endpoint_id, uint32_t cluster_id,
                                                      const char *rainmaker_name)
{
    const matter_sensor_kind_t kind = matter_sensor_kind_from_cluster(cluster_id);
    if (kind == MATTER_SENSOR_KIND_UNKNOWN) {
        return false;
    }
    return add_discovered_sensor_kind(node_id, endpoint_id, 0, cluster_id, kind, rainmaker_name);
}

bool matter_device_list_add_discovered_endpoint(uint64_t node_id, uint16_t endpoint_id, uint32_t device_type_id,
                                                matter_device_type_t device_type, const char *rainmaker_name)
{
    if (device_type == MATTER_DEVICE_UNKNOWN) {
        return false;
    }
    if (device_type == MATTER_DEVICE_SENSOR) {
        return add_discovered_sensor_endpoint(node_id, endpoint_id, device_type_id,
                                              matter_sensor_kind_from_device_type_id(device_type_id), rainmaker_name);
    }
    if (endpoint_id == kRootEndpoint) {
        return false;
    }

    bool added = false;
    matter_device_list_lock();
    if (!matter_device_list_find_locked(node_id, endpoint_id) &&
            (find_unknown_node_locked(node_id) || matter_device_list.device_num < kMatterDeviceListMaxDevices)) {
        matter_device_list_node_t *entry = find_unknown_node_locked(node_id);
        const bool reused_placeholder = entry != NULL;
        matter_device_list_node_t *next = entry ? entry->next : NULL;
        char name[sizeof(entry->name)] = {0};
        if (entry) {
            strlcpy(name, entry->name, sizeof(name));
            memset(entry, 0, sizeof(*entry));
            entry->next = next;
        } else {
            entry = (matter_device_list_node_t *)calloc(1, sizeof(matter_device_list_node_t));
        }
        if (entry) {
            entry->node_id = node_id;
            entry->endpoint_id = endpoint_id;
            entry->device_type_id = device_type_id;
            entry->device_type = device_type;
            if (device_type == MATTER_DEVICE_LIGHT) {
                entry->state.light.level = 254;
                entry->state.light.cct_mireds = 250;
                entry->state.light.hue = 32;
                entry->state.light.saturation = 178;
            } else if (device_type == MATTER_DEVICE_DOOR_LOCK) {
                entry->state.door_lock.lock_state = 0xFF;
            } else if (device_type == MATTER_DEVICE_RVC) {
                entry->state.rvc.operational_state = 0xFF;
                entry->state.rvc.clean_mode = MATTER_RVC_MODE_UNKNOWN;
                entry->state.rvc.start_mode = MATTER_RVC_MODE_UNKNOWN;
            }
            if (rainmaker_name && rainmaker_name[0]) {
                snprintf(entry->name, sizeof(entry->name), "%s", rainmaker_name);
            } else if (name[0]) {
                snprintf(entry->name, sizeof(entry->name), "%s", name);
            } else {
                snprintf(entry->name, sizeof(entry->name), "%s %u", device_name_for(device_type), endpoint_id);
            }

            if (!reused_placeholder) {
                append_node_locked(entry);
            }
            added = true;
        }
    }
    matter_device_list_unlock();

    return added;
}
