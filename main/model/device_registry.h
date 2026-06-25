#pragma once

#include <app_rmaker_matter_device_list.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MATTER_RVC_MODE_UNKNOWN UINT8_MAX
#define MATTER_SENSOR_INVALID_ENDPOINT UINT16_MAX

typedef enum {
    MATTER_DEVICE_LIGHT = 0,
    MATTER_DEVICE_SWITCH,
    MATTER_DEVICE_RVC,
    MATTER_DEVICE_DOOR_LOCK,
    MATTER_DEVICE_SENSOR,
    MATTER_DEVICE_UNKNOWN,
} matter_device_type_t;

typedef enum {
    MATTER_SENSOR_KIND_TEMPERATURE = 0,
    MATTER_SENSOR_KIND_HUMIDITY,
    MATTER_SENSOR_KIND_OCCUPANCY,
    MATTER_SENSOR_KIND_ILLUMINANCE,
    MATTER_SENSOR_KIND_COUNT,
    MATTER_SENSOR_KIND_UNKNOWN = UINT8_MAX,
} matter_sensor_kind_t;

typedef struct {
    bool onoff;
    uint8_t level;
    uint16_t cct_mireds;
    uint8_t hue;
    uint8_t saturation;
} matter_light_state_t;

typedef struct {
    bool onoff;
} matter_switch_state_t;

typedef struct {
    uint8_t lock_state;
} matter_door_lock_state_t;

typedef struct {
    uint8_t operational_state;
    uint8_t clean_mode;
    uint8_t start_mode;
    uint32_t changed_at_ms;
} matter_rvc_state_t;

typedef struct {
    uint32_t changed_at_ms;
    uint16_t values[MATTER_SENSOR_KIND_COUNT];
    uint16_t endpoint_ids[MATTER_SENSOR_KIND_COUNT];
    uint8_t present_mask;
    uint8_t online_mask;
    uint8_t focus_kind;
} matter_sensor_state_t;

static inline bool matter_sensor_kind_valid(matter_sensor_kind_t kind)
{
    return kind < MATTER_SENSOR_KIND_COUNT;
}

static inline uint8_t matter_sensor_kind_mask(matter_sensor_kind_t kind)
{
    return matter_sensor_kind_valid(kind) ? (uint8_t)(1U << (uint8_t)kind) : 0;
}

static inline bool matter_sensor_present(const matter_sensor_state_t *sensor, matter_sensor_kind_t kind)
{
    return sensor && (sensor->present_mask & matter_sensor_kind_mask(kind));
}

static inline bool matter_sensor_online(const matter_sensor_state_t *sensor, matter_sensor_kind_t kind)
{
    return sensor && (sensor->online_mask & matter_sensor_kind_mask(kind));
}

static inline uint16_t matter_sensor_endpoint(const matter_sensor_state_t *sensor, matter_sensor_kind_t kind)
{
    return matter_sensor_present(sensor, kind) ? sensor->endpoint_ids[kind] : MATTER_SENSOR_INVALID_ENDPOINT;
}

static inline int32_t matter_sensor_value(const matter_sensor_state_t *sensor, matter_sensor_kind_t kind)
{
    if (!sensor || !matter_sensor_kind_valid(kind)) {
        return 0;
    }
    if (kind == MATTER_SENSOR_KIND_TEMPERATURE) {
        return (int16_t)sensor->values[kind];
    }
    return sensor->values[kind];
}

static inline void matter_sensor_set_value(matter_sensor_state_t *sensor, matter_sensor_kind_t kind, int32_t value)
{
    if (!sensor || !matter_sensor_kind_valid(kind)) {
        return;
    }
    sensor->values[kind] = (uint16_t)value;
}

static inline void matter_sensor_set_endpoint(matter_sensor_state_t *sensor, matter_sensor_kind_t kind,
                                              uint16_t endpoint_id)
{
    if (!sensor || !matter_sensor_kind_valid(kind)) {
        return;
    }
    sensor->endpoint_ids[kind] = endpoint_id;
    sensor->present_mask |= matter_sensor_kind_mask(kind);
}

static inline void matter_sensor_set_online(matter_sensor_state_t *sensor, matter_sensor_kind_t kind, bool online)
{
    if (!sensor || !matter_sensor_kind_valid(kind)) {
        return;
    }
    const uint8_t mask = matter_sensor_kind_mask(kind);
    if (online) {
        sensor->online_mask |= mask;
    } else {
        sensor->online_mask &= (uint8_t)~mask;
    }
}

static inline void matter_sensor_mark_changed(matter_sensor_state_t *sensor, matter_sensor_kind_t kind, int64_t now_ms)
{
    if (!sensor || !matter_sensor_kind_valid(kind)) {
        return;
    }
    sensor->focus_kind = kind;
    sensor->changed_at_ms = (uint32_t)now_ms;
    if (sensor->changed_at_ms == 0) {
        sensor->changed_at_ms = 1;
    }
}

static inline uint32_t matter_sensor_changed_age_ms(const matter_sensor_state_t *sensor, int64_t now_ms)
{
    return sensor && sensor->changed_at_ms > 0 ? (uint32_t)((uint32_t)now_ms - sensor->changed_at_ms) : UINT32_MAX;
}

static inline bool matter_sensor_changed_within(const matter_sensor_state_t *sensor, int64_t now_ms,
                                                uint32_t window_ms)
{
    return matter_sensor_changed_age_ms(sensor, now_ms) < window_ms;
}

typedef union {
    matter_light_state_t light;
    matter_switch_state_t switch_device;
    matter_door_lock_state_t door_lock;
    matter_rvc_state_t rvc;
    matter_sensor_state_t sensor;
} matter_device_state_t;

typedef struct matter_device_list_node {
    uint64_t node_id;
    uint16_t endpoint_id;
    uint32_t device_type_id;
    matter_device_type_t device_type;
    char name[33];
    bool is_online;
    matter_device_state_t state;
    struct matter_device_list_node *next;
} matter_device_list_node_t;

typedef struct {
    size_t device_num;
    size_t online_num;
    matter_device_list_node_t *dev_list;
} matter_device_list_state_t;

typedef struct {
    uint64_t node_id;
    char name[sizeof(((matter_device_list_node_t *)0)->name)];
    bool is_rainmaker_device;
    bool is_metadata_fetched;
    bool has_rainmaker_endpoints;
    uint8_t endpoint_count;
    endpoint_entry_t endpoints[ESP_MATTER_DEVICE_MAX_ENDPOINT];
} matter_discovery_node_t;

void matter_device_list_lock(void);
bool matter_device_list_try_lock(void);
void matter_device_list_unlock(void);
matter_device_list_node_t *matter_device_list_find_locked(uint64_t node_id, uint16_t endpoint_id);
bool matter_device_list_set_online(uint64_t node_id, uint16_t endpoint_id, bool online);
void matter_device_list_mark_node_offline_locked(matter_device_list_node_t *node);
void matter_device_list_clear_unknown_locked(void);
void matter_device_list_add_rainmaker_placeholders_locked(const matter_discovery_node_t *nodes, size_t count);
void matter_device_list_prune_removed_locked(const matter_discovery_node_t *nodes, size_t count);
bool matter_device_list_add_discovered_endpoint(uint64_t node_id, uint16_t endpoint_id, uint32_t device_type_id,
                                                matter_device_type_t device_type, const char *rainmaker_name);
bool matter_device_list_add_discovered_sensor_cluster(uint64_t node_id, uint16_t endpoint_id, uint32_t cluster_id,
                                                       const char *rainmaker_name);

extern matter_device_list_state_t matter_device_list;

#ifdef __cplusplus
}
#endif
