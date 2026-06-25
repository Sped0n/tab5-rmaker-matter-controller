#include "ui_internal.h"

#include "app_matter_ctrl.h"
#include "devices/doorlock.h"
#include "devices/rvc.h"
#include "viewmodel/devices_view_model.h"
#include "icons.h"
#include "theme.h"

#include <esp_timer.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SENSOR_ROTATE_MS 1400
#define SENSOR_FLASH_MS  1200
#define RVC_FLASH_MS     1200
#define STATUS_BATTERY_REFRESH_MS 2000

static const matter_sensor_kind_t SENSOR_DISPLAY_ORDER[] = {
    MATTER_SENSOR_KIND_OCCUPANCY,
    MATTER_SENSOR_KIND_TEMPERATURE,
    MATTER_SENSOR_KIND_HUMIDITY,
    MATTER_SENSOR_KIND_ILLUMINANCE,
};

ui_screen_t ui_screen_id = UI_SCREEN_SPLASH;
ui_matter_state_t ui_state = UI_MATTER_EVT_LOADING;
bool ui_wifi_connected;
lv_obj_t *ui_status_wifi;
uint64_t ui_detail_node_id;
uint16_t ui_detail_endpoint_id;

static lv_obj_t *s_status_time;
static lv_obj_t *s_status_battery;
static lv_timer_t *s_status_time_timer;
static lv_timer_t *s_status_battery_timer;
static bool s_status_battery_valid;
static bool s_status_battery_charging;
static uint8_t s_status_battery_percent;

LV_IMAGE_DECLARE(espressif_logo_32);

void ui_load_screen(lv_obj_t *screen)
{
    if (screen && lv_screen_active() != screen) {
        lv_screen_load_anim(screen, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
    }
}

void ui_add_text(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color,
                 lv_align_t align, int32_t x, int32_t y, int32_t width)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    if (width > 0) {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    }
    lv_obj_align(label, align, x, y);
}

static const char *wifi_icon(void)
{
    return ui_wifi_connected ? ICON_WIFI_OK : ICON_WIFI_OFF;
}

static void update_status_time(void)
{
    if (!s_status_time || !lv_obj_is_valid(s_status_time)) {
        return;
    }
    char text[8];
    time_t now;
    struct tm timeinfo;
    time(&now);
    if (now < 1609459200 || localtime_r(&now, &timeinfo) == NULL) {
        snprintf(text, sizeof(text), "--:--");
    } else {
        snprintf(text, sizeof(text), "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
    }
    const char *current = lv_label_get_text(s_status_time);
    if (!current || strcmp(current, text) != 0) {
        lv_label_set_text(s_status_time, text);
    }
}

static void status_time_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    update_status_time();
}

static void status_battery_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    ui_status_battery_update_request_cb();
}

static const char *battery_icon(bool valid, bool charging, uint8_t percent)
{
    if (!valid) {
        return ICON_BATTERY_ALERT;
    }
    if (charging) {
        return ICON_BATTERY_CHARGE;
    }
    if (percent >= 95) {
        return ICON_BATTERY_FULL;
    }
    if (percent >= 60) {
        return ICON_BATTERY_60_99;
    }
    if (percent >= 40) {
        return ICON_BATTERY_40_60;
    }
    if (percent >= 20) {
        return ICON_BATTERY_20_40;
    }
    return ICON_BATTERY_ALERT;
}

void ui_update_status_battery(bool valid, bool charging, uint8_t percent)
{
    s_status_battery_valid = valid;
    s_status_battery_charging = charging;
    s_status_battery_percent = percent;
    if (!s_status_battery || !lv_obj_is_valid(s_status_battery)) {
        return;
    }

    const char *icon = battery_icon(valid, charging, percent);
    const char *current = lv_label_get_text(s_status_battery);
    if (!current || strcmp(current, icon) != 0) {
        lv_label_set_text(s_status_battery, icon);
    }
    lv_color_t color = UI_COLOR_TEXT;
    if (valid && charging) {
        color = UI_COLOR_ON;
    } else if (!valid) {
        color = lv_color_hex(0xFFD166);
    } else if (percent < 20) {
        color = lv_color_hex(0xFF5C5C);
    }
    lv_obj_set_style_text_color(s_status_battery, color, 0);
}

void ui_update_wifi_label(lv_obj_t *label)
{
    if (!label || !lv_obj_is_valid(label)) {
        return;
    }
    lv_label_set_text(label, wifi_icon());
    lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
}

void ui_update_status_wifi(void)
{
    ui_update_wifi_label(ui_status_wifi);
}

static void on_settings_clicked(lv_event_t *e)
{
    (void)e;
    ui_show_settings_locked();
}

void ui_make_status_bar(lv_obj_t *parent, const char *location)
{
    (void)location;
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), 56);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *logo = lv_image_create(bar);
    lv_image_set_src(logo, &espressif_logo_32);
    lv_obj_align(logo, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_remove_flag(logo, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(logo, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, "Matter Controller");
    lv_obj_set_style_text_color(title, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_width(title, 480);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 40, 0);

    lv_obj_t *right = lv_obj_create(bar);
    lv_obj_remove_style_all(right);
    lv_obj_set_size(right, 300, 56);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 12, 0);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *battery_box = lv_obj_create(right);
    lv_obj_remove_style_all(battery_box);
    lv_obj_set_size(battery_box, 56, 52);
    lv_obj_remove_flag(battery_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(battery_box, LV_OBJ_FLAG_CLICKABLE);

    s_status_battery = lv_label_create(battery_box);
    lv_obj_set_width(s_status_battery, 56);
    lv_label_set_long_mode(s_status_battery, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(s_status_battery, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_status_battery, UI_ICON_FONT_BATTERY, 0);
    lv_obj_align(s_status_battery, LV_ALIGN_CENTER, 0, 0);
    ui_update_status_battery(s_status_battery_valid, s_status_battery_charging, s_status_battery_percent);
    if (!s_status_battery_timer) {
        s_status_battery_timer = lv_timer_create(status_battery_timer_cb, STATUS_BATTERY_REFRESH_MS, NULL);
    } else {
        lv_timer_set_period(s_status_battery_timer, STATUS_BATTERY_REFRESH_MS);
    }

    ui_status_wifi = lv_label_create(right);
    lv_obj_set_style_text_font(ui_status_wifi, UI_ICON_FONT_M, 0);
    ui_update_status_wifi();

    lv_obj_t *settings = lv_button_create(right);
    lv_obj_set_size(settings, 52, 52);
    ui_theme_style_button(settings, false);
    lv_obj_set_style_pad_all(settings, 0, 0);
    lv_obj_add_event_cb(settings, on_settings_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *icon = lv_label_create(settings);
    lv_label_set_text(icon, ICON_SETTINGS);
    lv_obj_set_style_text_color(icon, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(icon, UI_ICON_FONT_M, 0);
    lv_obj_center(icon);

    lv_obj_t *time_box = lv_obj_create(right);
    lv_obj_remove_style_all(time_box);
    lv_obj_set_size(time_box, 78, 40);
    lv_obj_remove_flag(time_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(time_box, LV_OBJ_FLAG_CLICKABLE);

    s_status_time = lv_label_create(time_box);
    lv_obj_set_width(s_status_time, 78);
    lv_label_set_long_mode(s_status_time, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(s_status_time, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(s_status_time, UI_COLOR_TEXT_DIM, 0);
    lv_obj_set_style_text_font(s_status_time, &lv_font_montserrat_24, 0);
    lv_obj_align(s_status_time, LV_ALIGN_CENTER, 0, 0);
    update_status_time();
    if (!s_status_time_timer) {
        s_status_time_timer = lv_timer_create(status_time_timer_cb, 1000, NULL);
    }
}

lv_obj_t *ui_make_back_btn(lv_obj_t *parent, lv_event_cb_t cb)
{
    lv_obj_t *btn = ui_theme_make_back_btn(parent, cb);
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, 0, 80);
    return btn;
}

lv_obj_t *ui_make_nav_btn(lv_obj_t *parent, const char *label, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    ui_theme_style_back_btn(btn);
    lv_obj_set_size(btn, 64, 56);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *txt = lv_label_create(btn);
    lv_label_set_text(txt, label);
    lv_obj_center(txt);
    return btn;
}

lv_obj_t *ui_make_row(lv_obj_t *list, int32_t height)
{
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), height);
    lv_obj_set_style_bg_color(row, UI_COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 16, 0);
    lv_obj_set_style_pad_hor(row, 24, 0);
    lv_obj_set_style_pad_ver(row, 16, 0);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    return row;
}

void ui_add_row_label(lv_obj_t *row, const char *text)
{
    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, 220);
    lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
}

lv_obj_t *ui_add_spacer(lv_obj_t *row)
{
    lv_obj_t *spacer = lv_obj_create(row);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_height(spacer, 1);
    lv_obj_set_flex_grow(spacer, 1);
    return spacer;
}

lv_obj_t *ui_add_segment_button(lv_obj_t *row, const char *text, bool selected, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(row);
    lv_obj_set_size(btn, 140, 56);
    ui_theme_style_button(btn, selected);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_center(label);
    return btn;
}

const char *ui_type_name(matter_device_type_t type)
{
    switch (type) {
    case MATTER_DEVICE_LIGHT: return "Light";
    case MATTER_DEVICE_SWITCH: return "Switch";
    case MATTER_DEVICE_RVC: return "Vacuum";
    case MATTER_DEVICE_DOOR_LOCK: return "Door Lock";
    case MATTER_DEVICE_SENSOR: return "Sensor";
    default: return "Device";
    }
}

const char *ui_type_icon(matter_device_type_t type)
{
    switch (type) {
    case MATTER_DEVICE_LIGHT: return ICON_DEV_LIGHT;
    case MATTER_DEVICE_SWITCH: return ICON_DEV_BOLT;
    case MATTER_DEVICE_RVC: return ICON_DEV_RVC;
    case MATTER_DEVICE_DOOR_LOCK: return ICON_DEV_LOCK;
    case MATTER_DEVICE_SENSOR: return ICON_DEV_SENSOR;
    default: return "";
    }
}

lv_color_t ui_type_accent(matter_device_type_t type)
{
    switch (type) {
    case MATTER_DEVICE_LIGHT: return lv_color_hex(0xFFB347);
    case MATTER_DEVICE_SWITCH: return lv_color_hex(0xE6A23C);
    case MATTER_DEVICE_RVC: return RVC_ACCENT;
    case MATTER_DEVICE_DOOR_LOCK: return LOCK_ACCENT;
    case MATTER_DEVICE_SENSOR: return lv_color_hex(0x4FC3F7);
    default: return UI_COLOR_ACCENT;
    }
}

const char *ui_sensor_kind_name(matter_sensor_kind_t kind)
{
    switch (kind) {
    case MATTER_SENSOR_KIND_TEMPERATURE: return "Temperature";
    case MATTER_SENSOR_KIND_HUMIDITY: return "Humidity";
    case MATTER_SENSOR_KIND_OCCUPANCY: return "Occupancy";
    case MATTER_SENSOR_KIND_ILLUMINANCE: return "Illuminance";
    default: return "Sensor";
    }
}

lv_color_t ui_sensor_kind_accent(matter_sensor_kind_t kind)
{
    switch (kind) {
    case MATTER_SENSOR_KIND_TEMPERATURE: return lv_color_hex(0xFF9F6E);
    case MATTER_SENSOR_KIND_HUMIDITY: return lv_color_hex(0x4FC3F7);
    case MATTER_SENSOR_KIND_OCCUPANCY: return lv_color_hex(0x66BB6A);
    case MATTER_SENSOR_KIND_ILLUMINANCE: return lv_color_hex(0xFFD54F);
    default: return ui_type_accent(MATTER_DEVICE_SENSOR);
    }
}

static double illuminance_raw_to_lux(int32_t value)
{
    if (value == 0) {
        return 0.0;
    }
    return pow(10.0, ((double)value - 1.0) / 10000.0);
}

void ui_format_sensor_value(const matter_sensor_state_t *sensor, matter_sensor_kind_t kind, char *buf, size_t len)
{
    if (!sensor || !buf || len == 0 || kind >= MATTER_SENSOR_KIND_COUNT || !matter_sensor_present(sensor, kind)) {
        if (buf && len > 0) {
            snprintf(buf, len, "--");
        }
        return;
    }

    const bool online = matter_sensor_online(sensor, kind);
    const int32_t value = matter_sensor_value(sensor, kind);
    switch (kind) {
    case MATTER_SENSOR_KIND_TEMPERATURE:
        snprintf(buf, len, online ? "%.1f C" : "-- C", (double)value / 100.0);
        break;
    case MATTER_SENSOR_KIND_HUMIDITY:
        snprintf(buf, len, online ? "%.1f %%" : "-- %%", (double)value / 100.0);
        break;
    case MATTER_SENSOR_KIND_OCCUPANCY:
        snprintf(buf, len, "%s", online ? (value ? "OCCUPIED" : "CLEAR") : "--");
        break;
    case MATTER_SENSOR_KIND_ILLUMINANCE:
        if (!online || value == 0xFFFF) {
            snprintf(buf, len, "-- lx");
        } else {
            const double lux = illuminance_raw_to_lux(value);
            if (lux >= 1000.0) {
                snprintf(buf, len, "%.1f klx", lux / 1000.0);
            } else {
                snprintf(buf, len, "%.0f lx", lux);
            }
        }
        break;
    default:
        snprintf(buf, len, "--");
        break;
    }
}

matter_sensor_kind_t ui_sensor_display_kind(const matter_sensor_state_t *sensor, int64_t now_ms)
{
    if (!sensor) {
        return MATTER_SENSOR_KIND_UNKNOWN;
    }
    if (sensor->focus_kind < MATTER_SENSOR_KIND_COUNT && matter_sensor_present(sensor, sensor->focus_kind) &&
            matter_sensor_changed_within(sensor, now_ms, SENSOR_ROTATE_MS)) {
        return sensor->focus_kind;
    }

    size_t count = 0;
    for (size_t i = 0; i < sizeof(SENSOR_DISPLAY_ORDER) / sizeof(SENSOR_DISPLAY_ORDER[0]); ++i) {
        if (matter_sensor_present(sensor, SENSOR_DISPLAY_ORDER[i])) {
            ++count;
        }
    }
    if (count == 0) {
        return MATTER_SENSOR_KIND_UNKNOWN;
    }

    size_t selected = (size_t)((now_ms / SENSOR_ROTATE_MS) % count);
    for (size_t i = 0; i < sizeof(SENSOR_DISPLAY_ORDER) / sizeof(SENSOR_DISPLAY_ORDER[0]); ++i) {
        matter_sensor_kind_t kind = SENSOR_DISPLAY_ORDER[i];
        if (matter_sensor_present(sensor, kind) && selected-- == 0) {
            return kind;
        }
    }
    return MATTER_SENSOR_KIND_UNKNOWN;
}

bool ui_sensor_flash_active(const matter_sensor_state_t *sensor, int64_t now_ms)
{
    return matter_sensor_changed_within(sensor, now_ms, SENSOR_FLASH_MS);
}

bool ui_rvc_flash_active(const matter_rvc_state_t *rvc, int64_t now_ms)
{
    return rvc && rvc->changed_at_ms > 0 && (uint32_t)((uint32_t)now_ms - rvc->changed_at_ms) < RVC_FLASH_MS;
}

void ui_format_node_state(const matter_device_list_node_t *node, char *buf, size_t len)
{
    switch (node->device_type) {
    case MATTER_DEVICE_LIGHT:
        snprintf(buf, len, "%s", node->is_online ? (node->state.light.onoff ? "ON" : "OFF") : "OFFLINE");
        break;
    case MATTER_DEVICE_SWITCH:
        snprintf(buf, len, "%s", node->is_online ? (node->state.switch_device.onoff ? "ON" : "OFF") : "OFFLINE");
        break;
    case MATTER_DEVICE_DOOR_LOCK:
        snprintf(buf, len, "%s", node->is_online ? matter_doorlock_state_name(node->state.door_lock.lock_state)
                 : "OFFLINE");
        break;
    case MATTER_DEVICE_RVC:
        if (node->is_online) {
            matter_rvc_format_operational_state(node->node_id, node->endpoint_id, node->state.rvc.operational_state, buf,
                                                len);
        } else {
            snprintf(buf, len, "OFFLINE");
        }
        break;
    case MATTER_DEVICE_SENSOR: {
        const int64_t now_ms = esp_timer_get_time() / 1000;
        const matter_sensor_kind_t kind = ui_sensor_display_kind(&node->state.sensor, now_ms);
        ui_format_sensor_value(&node->state.sensor, kind, buf, len);
        break;
    }
    default:
        snprintf(buf, len, "%s", node->is_online ? "ONLINE" : "OFFLINE");
        break;
    }
}

bool ui_snapshot_node(uint64_t node_id, uint16_t endpoint_id, matter_device_list_node_t *out)
{
    return devices_vm_get_device(node_id, endpoint_id, out);
}

void ui_tile_ctx_free(lv_event_t *e)
{
    free(lv_event_get_user_data(e));
}

void ui_go_back(lv_event_t *e)
{
    (void)e;
    if (matter_ctrl_is_provisioned()) {
        ui_show_devices_locked();
    } else {
        ui_show_home_locked();
    }
}
