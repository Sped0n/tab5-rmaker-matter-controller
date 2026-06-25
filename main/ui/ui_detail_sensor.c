#include "ui_internal.h"

#include "theme.h"

#include <esp_timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SENSOR_DETAIL_FLASH_MS 1200

static const matter_sensor_kind_t SENSOR_DETAIL_ORDER[] = {
    MATTER_SENSOR_KIND_OCCUPANCY,
    MATTER_SENSOR_KIND_TEMPERATURE,
    MATTER_SENSOR_KIND_HUMIDITY,
    MATTER_SENSOR_KIND_ILLUMINANCE,
};

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
} sensor_flash_ctx_t;

static lv_obj_t *s_sensor_rows[MATTER_SENSOR_KIND_COUNT];
static lv_obj_t *s_sensor_values[MATTER_SENSOR_KIND_COUNT];
static lv_timer_t *s_sensor_flash_timer;

static void delete_sensor_flash_timer(void)
{
    if (!s_sensor_flash_timer) {
        return;
    }
    sensor_flash_ctx_t *ctx = (sensor_flash_ctx_t *)lv_timer_get_user_data(s_sensor_flash_timer);
    lv_timer_delete(s_sensor_flash_timer);
    s_sensor_flash_timer = NULL;
    free(ctx);
}

static void sensor_flash_clear_cb(lv_timer_t *timer)
{
    if (timer == s_sensor_flash_timer) {
        s_sensor_flash_timer = NULL;
    }
    sensor_flash_ctx_t *ctx = (sensor_flash_ctx_t *)lv_timer_get_user_data(timer);
    if (ctx && ui_screen_id == UI_SCREEN_DETAIL && ui_detail_node_id == ctx->node_id &&
        ui_detail_endpoint_id == ctx->endpoint_id) {
        ui_refresh_detail_locked();
    }
    free(ctx);
}

void ui_detail_sensor_forget(void)
{
    memset(s_sensor_rows, 0, sizeof(s_sensor_rows));
    memset(s_sensor_values, 0, sizeof(s_sensor_values));
    delete_sensor_flash_timer();
}

static size_t sensor_present_count(const matter_sensor_state_t *sensor)
{
    size_t count = 0;
    for (size_t i = 0; i < sizeof(SENSOR_DETAIL_ORDER) / sizeof(SENSOR_DETAIL_ORDER[0]); ++i) {
        if (matter_sensor_present(sensor, SENSOR_DETAIL_ORDER[i])) {
            ++count;
        }
    }
    return count;
}

static lv_obj_t *make_sensor_list(lv_obj_t *scr, size_t count)
{
    lv_obj_t *list = lv_obj_create(scr);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, LV_PCT(100), LV_PCT(70));
    lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(list, 12, 0);
    if (count > 4) {
        lv_obj_set_scroll_dir(list, LV_DIR_VER);
    } else {
        lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    }
    return list;
}

static void add_sensor_row(lv_obj_t *parent, const matter_sensor_state_t *sensor, matter_sensor_kind_t kind,
                           bool highlight)
{
    char value[32];
    ui_format_sensor_value(sensor, kind, value, sizeof(value));
    const lv_color_t accent = ui_sensor_kind_accent(kind);

    lv_obj_t *row = ui_make_row(parent, 96);
    s_sensor_rows[kind] = row;
    lv_obj_set_style_border_width(row, highlight ? 2 : 1, 0);
    lv_obj_set_style_border_color(row, highlight ? accent : UI_COLOR_BORDER_DIM, 0);

    lv_obj_t *dot = lv_obj_create(row);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 8, 38);
    lv_obj_set_style_bg_color(dot, accent, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(dot, 4, 0);

    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, ui_sensor_kind_name(kind));
    lv_obj_set_width(label, 260);
    lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);

    ui_add_spacer(row);

    lv_obj_t *value_label = lv_label_create(row);
    s_sensor_values[kind] = value_label;
    lv_label_set_text(value_label, value);
    lv_obj_set_width(value_label, 260);
    lv_obj_set_style_text_align(value_label, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(value_label, highlight ? accent : UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(value_label, &lv_font_montserrat_32, 0);
    lv_label_set_long_mode(value_label, LV_LABEL_LONG_DOT);
}

static void schedule_sensor_flash_clear(const matter_device_list_node_t *node, int64_t now_ms)
{
    if (s_sensor_flash_timer) {
        delete_sensor_flash_timer();
    }
    if (!ui_sensor_flash_active(&node->state.sensor, now_ms)) {
        return;
    }

    sensor_flash_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return;
    }
    ctx->node_id = node->node_id;
    ctx->endpoint_id = node->endpoint_id;
    int64_t delay = SENSOR_DETAIL_FLASH_MS - matter_sensor_changed_age_ms(&node->state.sensor, now_ms);
    if (delay < 1) {
        delay = 1;
    }
    s_sensor_flash_timer = lv_timer_create(sensor_flash_clear_cb, (uint32_t)delay, ctx);
    if (s_sensor_flash_timer) {
        lv_timer_set_repeat_count(s_sensor_flash_timer, 1);
    } else {
        free(ctx);
    }
}

void ui_detail_add_sensor_card(lv_obj_t *scr, const matter_device_list_node_t *node)
{
    ui_detail_sensor_forget();

    const matter_sensor_state_t *sensor = &node->state.sensor;
    const int64_t now_ms = esp_timer_get_time() / 1000;
    const bool flash = ui_sensor_flash_active(sensor, now_ms);
    const matter_sensor_kind_t focus_kind = sensor->focus_kind;
    const size_t count = sensor_present_count(sensor);

    lv_obj_t *list = make_sensor_list(scr, count);

    if (count == 0) {
        lv_obj_t *row = ui_make_row(list, 96);
        ui_add_text(row, "No sensor endpoints found", &lv_font_montserrat_24, UI_COLOR_TEXT_DIM,
                    LV_ALIGN_CENTER, 0, 0, 0);
        return;
    }

    for (size_t i = 0; i < sizeof(SENSOR_DETAIL_ORDER) / sizeof(SENSOR_DETAIL_ORDER[0]); ++i) {
        matter_sensor_kind_t kind = SENSOR_DETAIL_ORDER[i];
        if (matter_sensor_present(sensor, kind)) {
            add_sensor_row(list, sensor, kind, flash && focus_kind == kind);
        }
    }

    if (flash) {
        schedule_sensor_flash_clear(node, now_ms);
    }
}

void ui_detail_update_sensor_card(const matter_device_list_node_t *node)
{
    if (!node || node->device_type != MATTER_DEVICE_SENSOR) {
        return;
    }

    const matter_sensor_state_t *sensor = &node->state.sensor;
    const int64_t now_ms = esp_timer_get_time() / 1000;
    const bool flash = ui_sensor_flash_active(sensor, now_ms);
    const matter_sensor_kind_t focus_kind = sensor->focus_kind;

    for (size_t i = 0; i < sizeof(SENSOR_DETAIL_ORDER) / sizeof(SENSOR_DETAIL_ORDER[0]); ++i) {
        matter_sensor_kind_t kind = SENSOR_DETAIL_ORDER[i];
        if (!matter_sensor_present(sensor, kind)) {
            continue;
        }
        if (!s_sensor_rows[kind] || !s_sensor_values[kind] || !lv_obj_is_valid(s_sensor_rows[kind]) ||
            !lv_obj_is_valid(s_sensor_values[kind])) {
            ui_show_detail_locked(node->node_id, node->endpoint_id);
            return;
        }

        char value[32];
        const lv_color_t accent = ui_sensor_kind_accent(kind);
        const bool highlight = flash && focus_kind == kind;
        ui_format_sensor_value(sensor, kind, value, sizeof(value));
        lv_label_set_text(s_sensor_values[kind], value);
        lv_obj_set_style_text_color(s_sensor_values[kind], highlight ? accent : UI_COLOR_TEXT, 0);
        lv_obj_set_style_border_width(s_sensor_rows[kind], highlight ? 2 : 1, 0);
        lv_obj_set_style_border_color(s_sensor_rows[kind], highlight ? accent : UI_COLOR_BORDER_DIM, 0);
    }
    schedule_sensor_flash_clear(node, now_ms);
}
