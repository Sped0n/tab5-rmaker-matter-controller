#pragma once

#include "model/device_registry.h"
#include "ui_main.h"

#include "lvgl.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEVICES_ACCENT lv_color_hex(0x4FC3F7)
#define RVC_ACCENT     lv_color_hex(0xA78BFA)
#define LOCK_ACCENT    lv_color_hex(0xFF7043)

typedef enum {
    UI_SCREEN_SPLASH,
    UI_SCREEN_HOME,
    UI_SCREEN_DEVICES,
    UI_SCREEN_DETAIL,
    UI_SCREEN_SETTINGS,
} ui_screen_t;

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    matter_device_type_t device_type;
    char icon[8];
    char name[33];
    char state[64];
    lv_color_t accent;
    bool online;
    bool onoff;
    bool flash;
} ui_tile_ctx_t;

extern ui_screen_t ui_screen_id;
extern ui_matter_state_t ui_state;
extern bool ui_wifi_connected;
extern lv_obj_t *ui_status_wifi;
extern uint64_t ui_detail_node_id;
extern uint16_t ui_detail_endpoint_id;

void ui_load_screen(lv_obj_t *screen);
void ui_add_text(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color,
                 lv_align_t align, int32_t x, int32_t y, int32_t width);
void ui_update_wifi_label(lv_obj_t *label);
void ui_update_status_wifi(void);
void ui_update_status_battery(bool valid, bool charging, uint8_t percent);
void ui_make_status_bar(lv_obj_t *parent, const char *location);
lv_obj_t *ui_make_back_btn(lv_obj_t *parent, lv_event_cb_t cb);
lv_obj_t *ui_make_nav_btn(lv_obj_t *parent, const char *label, lv_event_cb_t cb);
lv_obj_t *ui_make_row(lv_obj_t *list, int32_t height);
void ui_add_row_label(lv_obj_t *row, const char *text);
lv_obj_t *ui_add_spacer(lv_obj_t *row);
lv_obj_t *ui_add_segment_button(lv_obj_t *row, const char *text, bool selected, lv_event_cb_t cb, void *user_data);
const char *ui_type_name(matter_device_type_t type);
const char *ui_type_icon(matter_device_type_t type);
lv_color_t ui_type_accent(matter_device_type_t type);
void ui_format_node_state(const matter_device_list_node_t *node, char *buf, size_t len);
const char *ui_sensor_kind_name(matter_sensor_kind_t kind);
lv_color_t ui_sensor_kind_accent(matter_sensor_kind_t kind);
void ui_format_sensor_value(const matter_sensor_state_t *sensor, matter_sensor_kind_t kind, char *buf, size_t len);
matter_sensor_kind_t ui_sensor_display_kind(const matter_sensor_state_t *sensor, int64_t now_ms);
bool ui_sensor_flash_active(const matter_sensor_state_t *sensor, int64_t now_ms);
bool ui_rvc_flash_active(const matter_rvc_state_t *rvc, int64_t now_ms);
bool ui_snapshot_node(uint64_t node_id, uint16_t endpoint_id, matter_device_list_node_t *out);
void ui_tile_ctx_free(lv_event_t *e);
void ui_go_back(lv_event_t *e);

void ui_detail_add_light_controls(lv_obj_t *scr, const matter_device_list_node_t *node);
void ui_detail_update_light_controls(const matter_device_list_node_t *node);
void ui_detail_light_forget(void);
void ui_detail_add_rvc_actions(lv_obj_t *row, const matter_device_list_node_t *node);
void ui_detail_add_rvc_clean_mode_controls(lv_obj_t *scr, const matter_device_list_node_t *node);
void ui_detail_update_rvc_controls(const matter_device_list_node_t *node);
void ui_detail_rvc_forget(void);
void ui_detail_add_sensor_card(lv_obj_t *scr, const matter_device_list_node_t *node);
void ui_detail_update_sensor_card(const matter_device_list_node_t *node);
void ui_detail_sensor_forget(void);

void ui_show_home_locked(void);
void ui_home_forget(void);
void ui_update_home_status(void);
void ui_show_devices_locked(void);
void ui_render_devices(void);
void ui_devices_reset(void);
void ui_devices_forget(void);
void ui_show_detail_locked(uint64_t node_id, uint16_t endpoint_id);
void ui_refresh_detail_locked(void);
void ui_detail_forget(void);
void ui_show_settings_locked(void);
void ui_settings_forget(void);
void ui_settings_update_reload_locked(void);
void ui_prepare_display_reconfigure_locked(void);
void ui_restore_after_display_reconfigure_locked(ui_screen_t screen, uint64_t node_id, uint16_t endpoint_id);
