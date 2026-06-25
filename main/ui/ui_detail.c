#include "ui_internal.h"

#include "devices/onoff.h"
#include "theme.h"

#include <esp_check.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static lv_obj_t *s_screen;
static lv_obj_t *s_summary_state;
static lv_obj_t *s_door_lock_state;

static void on_deleted(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == s_screen) {
        ui_detail_forget();
    }
}

void ui_detail_forget(void)
{
    s_screen = NULL;
    s_summary_state = NULL;
    s_door_lock_state = NULL;
    ui_detail_light_forget();
    ui_detail_rvc_forget();
    ui_detail_sensor_forget();
}

static void on_toggle(lv_event_t *e)
{
    ui_tile_ctx_t *ctx = (ui_tile_ctx_t *)lv_event_get_user_data(e);
    if (ctx) {
        const bool desired_on = !ctx->onoff;
        ctx->onoff = desired_on;
        ESP_ERROR_CHECK_WITHOUT_ABORT(matter_onoff_set(ctx->node_id, ctx->endpoint_id, desired_on));
    }
}

static void add_action_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    ui_theme_style_back_btn(btn);
    lv_obj_set_size(btn, 140, 60);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
    ui_add_text(btn, text, &lv_font_montserrat_20, UI_COLOR_TEXT, LV_ALIGN_CENTER, 0, 0, 0);
}

static void add_summary_card(lv_obj_t *scr, const matter_device_list_node_t *node)
{
    lv_obj_t *card = lv_obj_create(scr);
    lv_obj_set_size(card, LV_PCT(100), 300);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 220);
    ui_theme_style_muted_tile_static(card, ui_type_accent(node->device_type));
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    char state[96];
    ui_format_node_state(node, state, sizeof(state));
    ui_add_text(card, "State", &lv_font_montserrat_20, UI_COLOR_TEXT_DIM, LV_ALIGN_TOP_LEFT, 0, 0, 0);
    s_summary_state = lv_label_create(card);
    lv_label_set_text(s_summary_state, state);
    lv_obj_set_style_text_font(s_summary_state, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_summary_state, UI_COLOR_TEXT, 0);
    lv_obj_set_width(s_summary_state, 800);
    lv_label_set_long_mode(s_summary_state, LV_LABEL_LONG_DOT);
    lv_obj_align(s_summary_state, LV_ALIGN_TOP_LEFT, 0, 42);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 72);
    lv_obj_align(row, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 12, 0);

    if (node->is_online && node->device_type == MATTER_DEVICE_SWITCH) {
        ui_tile_ctx_t *ctx = calloc(1, sizeof(*ctx));
        if (ctx) {
            ctx->node_id = node->node_id;
            ctx->endpoint_id = node->endpoint_id;
            ctx->onoff = node->state.switch_device.onoff;
            add_action_button(row, "Toggle", on_toggle, ctx);
            lv_obj_add_event_cb(lv_obj_get_child(row, lv_obj_get_child_cnt(row) - 1), ui_tile_ctx_free,
                                LV_EVENT_DELETE, ctx);
        }
    } else if (node->is_online && node->device_type == MATTER_DEVICE_RVC) {
        ui_detail_add_rvc_actions(row, node);
    } else {
        ui_add_text(row, "Display only", &lv_font_montserrat_20, UI_COLOR_TEXT_DIM, LV_ALIGN_LEFT_MID, 0, 0, 0);
    }
}

static void add_door_lock_row(lv_obj_t *scr, const matter_device_list_node_t *node)
{
    lv_obj_t *list = lv_obj_create(scr);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, LV_PCT(100), LV_PCT(70));
    lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(list, 12, 0);
    lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLLABLE);

    char state[64];
    ui_format_node_state(node, state, sizeof(state));

    lv_obj_t *row = ui_make_row(list, 96);
    ui_add_row_label(row, "State");
    ui_add_spacer(row);

    lv_obj_t *label = lv_label_create(row);
    s_door_lock_state = label;
    lv_label_set_text(label, state);
    lv_obj_set_width(label, 260);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_32, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
}

void ui_refresh_detail_locked(void)
{
    if (ui_screen_id != UI_SCREEN_DETAIL || !s_screen || !lv_obj_is_valid(s_screen)) {
        return;
    }

    matter_device_list_node_t node;
    if (!ui_snapshot_node(ui_detail_node_id, ui_detail_endpoint_id, &node)) {
        return;
    }

    char state[96];
    switch (node.device_type) {
    case MATTER_DEVICE_LIGHT:
        ui_detail_update_light_controls(&node);
        break;
    case MATTER_DEVICE_SENSOR:
        ui_detail_update_sensor_card(&node);
        break;
    case MATTER_DEVICE_DOOR_LOCK:
        if (s_door_lock_state && lv_obj_is_valid(s_door_lock_state)) {
            ui_format_node_state(&node, state, sizeof(state));
            lv_label_set_text(s_door_lock_state, state);
        }
        break;
    case MATTER_DEVICE_RVC:
        if (s_summary_state && lv_obj_is_valid(s_summary_state)) {
            ui_format_node_state(&node, state, sizeof(state));
            lv_label_set_text(s_summary_state, state);
        }
        ui_detail_update_rvc_controls(&node);
        break;
    default:
        if (s_summary_state && lv_obj_is_valid(s_summary_state)) {
            ui_format_node_state(&node, state, sizeof(state));
            lv_label_set_text(s_summary_state, state);
        }
        break;
    }
}

void ui_show_detail_locked(uint64_t node_id, uint16_t endpoint_id)
{
    matter_device_list_node_t node;
    if (!ui_snapshot_node(node_id, endpoint_id, &node)) {
        return;
    }

    ui_screen_id = UI_SCREEN_DETAIL;
    ui_detail_node_id = node.node_id;
    ui_detail_endpoint_id = node.endpoint_id;
    s_summary_state = NULL;
    s_door_lock_state = NULL;
    ui_detail_light_forget();
    ui_detail_rvc_forget();
    ui_detail_sensor_forget();
    lv_obj_t *scr = lv_obj_create(NULL);
    s_screen = scr;
    lv_obj_add_event_cb(scr, on_deleted, LV_EVENT_DELETE, NULL);
    ui_theme_apply_root(scr);
    ui_theme_add_accent_strip(scr, ui_type_accent(node.device_type));
    ui_make_status_bar(scr, "Devices  >  Detail");
    ui_make_back_btn(scr, ui_go_back);

    char type_buf[64];
    snprintf(type_buf, sizeof(type_buf), "%s (0x%" PRIX64 ")", ui_type_name(node.device_type), node.node_id);
    ui_add_text(scr, type_buf, &lv_font_montserrat_20, UI_COLOR_TEXT_DIM, LV_ALIGN_TOP_LEFT, 200, 76, 560);
    ui_add_text(scr, node.name[0] ? node.name : ui_type_name(node.device_type), &lv_font_montserrat_48,
                UI_COLOR_TEXT, LV_ALIGN_TOP_LEFT, 200, 108, 680);

    if (node.device_type == MATTER_DEVICE_LIGHT) {
        ui_detail_add_light_controls(scr, &node);
    } else if (node.device_type == MATTER_DEVICE_SENSOR) {
        ui_detail_add_sensor_card(scr, &node);
    } else if (node.device_type == MATTER_DEVICE_DOOR_LOCK) {
        add_door_lock_row(scr, &node);
    } else {
        add_summary_card(scr, &node);
        if (node.device_type == MATTER_DEVICE_RVC) {
            ui_detail_add_rvc_clean_mode_controls(scr, &node);
        }
    }

    ui_load_screen(scr);
}
