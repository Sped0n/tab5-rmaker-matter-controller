#include "ui_main.h"

#include "viewmodel/devices_view_model.h"
#include "app_matter_ctrl.h"
#include "icons.h"
#include "theme.h"
#include "tile_size.h"
#include "ui_internal.h"
#include "ui_platform.h"

#include "app_power_manager.h"

#include <esp_check.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define UI_WORK_MATTER_UPDATE (1U << 0)
#define UI_WORK_WIFI_UPDATE   (1U << 1)
#define UI_WORK_LOCK_BANNER   (1U << 2)
#define UI_WORK_DEVICE_PROGRESS (1U << 3)
#define UI_WORK_DEVICE_RENDER (1U << 4)
#define UI_WORK_RELOAD        (1U << 5)
#define UI_WORK_BATTERY_UPDATE (1U << 6)
#define UI_REFRESH_DEBOUNCE_MS 120
#define UI_WORK_TASK_PRIORITY (tskIDLE_PRIORITY + 3)

static const char *TAG = "ui_main";
static bool s_started;
static lv_obj_t *s_banner;
static lv_obj_t *s_banner_icon;
static lv_obj_t *s_banner_name;
static lv_obj_t *s_banner_state;
static lv_timer_t *s_banner_timer;
static TaskHandle_t s_ui_work_task;
static portMUX_TYPE s_ui_work_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_pending_work;
static ui_matter_state_t s_pending_matter_state = UI_MATTER_EVT_LOADING;
static bool s_pending_wifi_connected;
static char s_pending_banner_name[33];
static char s_pending_banner_state[24];

static void banner_hide_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_banner && lv_obj_is_valid(s_banner)) {
        lv_obj_add_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
    }
    s_banner_timer = NULL;
}

static void queue_ui_work(uint32_t work)
{
    portENTER_CRITICAL(&s_ui_work_mux);
    s_pending_work |= work;
    TaskHandle_t task = s_ui_work_task;
    portEXIT_CRITICAL(&s_ui_work_mux);
    if (task) {
        xTaskNotifyGive(task);
    }
}

static void apply_matter_update_locked(ui_matter_state_t state)
{
    ui_state = state;
    if (matter_ctrl_is_provisioned() && (ui_screen_id == UI_SCREEN_HOME || ui_screen_id == UI_SCREEN_SPLASH)) {
        ui_show_devices_locked();
    } else if (!matter_ctrl_is_provisioned() && ui_screen_id != UI_SCREEN_HOME) {
        ui_show_home_locked();
    } else if (ui_screen_id == UI_SCREEN_SETTINGS) {
        ui_settings_update_reload_locked();
    } else if (ui_screen_id == UI_SCREEN_DETAIL) {
        ui_refresh_detail_locked();
    } else if (ui_screen_id != UI_SCREEN_SETTINGS) {
        ui_update_home_status();
    }
    if (ui_screen_id == UI_SCREEN_DEVICES) {
        ui_render_devices();
    }
}

static void apply_device_progress_locked(void)
{
    if (ui_screen_id == UI_SCREEN_HOME || ui_screen_id == UI_SCREEN_SPLASH) {
        ui_update_home_status();
    } else if (ui_screen_id == UI_SCREEN_DEVICES) {
        ui_render_devices();
    }
}

static void apply_lock_banner_locked(const char *name, const char *state)
{
    if (!s_banner || !lv_obj_is_valid(s_banner)) {
        s_banner = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_banner, 680, 96);
        ui_theme_style_button(s_banner, false);
        lv_obj_set_style_border_width(s_banner, 2, 0);
        lv_obj_set_style_pad_hor(s_banner, 24, 0);
        lv_obj_set_style_pad_ver(s_banner, 14, 0);
        lv_obj_set_flex_flow(s_banner, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(s_banner, 18, 0);
        lv_obj_remove_flag(s_banner, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s_banner, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(s_banner, LV_ALIGN_TOP_MID, 0, 16);

        s_banner_icon = lv_label_create(s_banner);
        lv_obj_set_style_text_color(s_banner_icon, LOCK_ACCENT, 0);
        lv_obj_set_style_text_font(s_banner_icon, UI_ICON_FONT_M, 0);

        lv_obj_t *text_box = lv_obj_create(s_banner);
        lv_obj_remove_style_all(text_box);
        lv_obj_set_size(text_box, 580, 68);
        lv_obj_set_flex_flow(text_box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(text_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_row(text_box, 2, 0);
        lv_obj_remove_flag(text_box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(text_box, LV_OBJ_FLAG_CLICKABLE);

        s_banner_name = lv_label_create(text_box);
        lv_obj_set_width(s_banner_name, LV_PCT(100));
        lv_label_set_long_mode(s_banner_name, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(s_banner_name, UI_COLOR_TEXT_DIM, 0);
        lv_obj_set_style_text_font(s_banner_name, &lv_font_montserrat_20, 0);

        s_banner_state = lv_label_create(text_box);
        lv_obj_set_width(s_banner_state, LV_PCT(100));
        lv_label_set_long_mode(s_banner_state, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(s_banner_state, UI_COLOR_TEXT, 0);
        lv_obj_set_style_text_font(s_banner_state, &lv_font_montserrat_32, 0);
    }
    const char *state_text = state && state[0] ? state : "Unknown";
    lv_label_set_text(s_banner_icon, strcmp(state_text, "Unlocked") == 0 ? ICON_DEV_LOCK_OPEN : ICON_DEV_LOCK);
    lv_label_set_text(s_banner_name, name && name[0] ? name : "Door lock");
    lv_label_set_text(s_banner_state, state_text);
    lv_obj_remove_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
    if (s_banner_timer) {
        lv_timer_delete(s_banner_timer);
    }
    s_banner_timer = lv_timer_create(banner_hide_cb, 3500, NULL);
    if (s_banner_timer) {
        lv_timer_set_repeat_count(s_banner_timer, 1);
    }
}

static void ui_work_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        uint32_t work;
        ui_matter_state_t matter_state;
        bool wifi_connected;
        char banner_name[sizeof(s_pending_banner_name)];
        char banner_state[sizeof(s_pending_banner_state)];

        portENTER_CRITICAL(&s_ui_work_mux);
        work = s_pending_work;
        s_pending_work = 0;
        matter_state = s_pending_matter_state;
        wifi_connected = s_pending_wifi_connected;
        strlcpy(banner_name, s_pending_banner_name, sizeof(banner_name));
        strlcpy(banner_state, s_pending_banner_state, sizeof(banner_state));
        portEXIT_CRITICAL(&s_ui_work_mux);

        if (work == 0) {
            continue;
        }
        if (work & UI_WORK_RELOAD) {
            ESP_LOGW(TAG, "Dispatch Reload request");
            devices_vm_request_reload();
            work &= ~UI_WORK_RELOAD;
            if (work == 0) {
                continue;
            }
        }
        if ((work & UI_WORK_MATTER_UPDATE) && matter_state == UI_MATTER_EVT_REFRESH) {
            vTaskDelay(pdMS_TO_TICKS(UI_REFRESH_DEBOUNCE_MS));
            portENTER_CRITICAL(&s_ui_work_mux);
            work |= s_pending_work;
            s_pending_work = 0;
            matter_state = s_pending_matter_state;
            wifi_connected = s_pending_wifi_connected;
            strlcpy(banner_name, s_pending_banner_name, sizeof(banner_name));
            strlcpy(banner_state, s_pending_banner_state, sizeof(banner_state));
            portEXIT_CRITICAL(&s_ui_work_mux);
        }
        bool battery_valid = false;
        bool battery_charging = false;
        uint8_t battery_percent = 0;
        if (work & UI_WORK_BATTERY_UPDATE) {
            app_power_manager_data_t power = {0};
            if (app_power_manager_read_battery(&power) == ESP_OK && power.present) {
                battery_valid = true;
                battery_charging = power.charging;
                battery_percent = power.percent;
            }
        }
        ui_acquire();
        if (work & UI_WORK_WIFI_UPDATE) {
            ui_wifi_connected = wifi_connected;
            ui_update_status_wifi();
            if (ui_screen_id == UI_SCREEN_HOME || ui_screen_id == UI_SCREEN_SPLASH) {
                ui_update_home_status();
            }
        }
        if (work & UI_WORK_MATTER_UPDATE) {
            apply_matter_update_locked(matter_state);
        }
        if (work & UI_WORK_DEVICE_PROGRESS) {
            apply_device_progress_locked();
        }
        if ((work & UI_WORK_DEVICE_RENDER) && ui_screen_id == UI_SCREEN_DEVICES) {
            ui_render_devices();
        }
        if (work & UI_WORK_LOCK_BANNER) {
            apply_lock_banner_locked(banner_name, banner_state);
        }
        if (work & UI_WORK_BATTERY_UPDATE) {
            ui_update_status_battery(battery_valid, battery_charging, battery_percent);
        }
        ui_release();
    }
}

esp_err_t ui_main_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(ui_platform_init(), TAG, "platform init failed");
    tile_size_init();

    ESP_LOGI(TAG, "Starting UI screens");
    ui_acquire();
    ui_show_home_locked();
    ui_release();
    ESP_RETURN_ON_ERROR(ui_platform_start(), TAG, "platform start failed");
    BaseType_t ret = xTaskCreate(ui_work_task, "ui_work", 8192, NULL, UI_WORK_TASK_PRIORITY, &s_ui_work_task);
    ESP_RETURN_ON_FALSE(ret == pdPASS, ESP_FAIL, TAG, "Failed to create UI work task");
    queue_ui_work(UI_WORK_BATTERY_UPDATE);
    ESP_LOGI(TAG, "UI screens started");
    s_started = true;
    return ESP_OK;
}

void ui_main_set_wifi(bool connected)
{
    portENTER_CRITICAL(&s_ui_work_mux);
    s_pending_wifi_connected = connected;
    portEXIT_CRITICAL(&s_ui_work_mux);
    queue_ui_work(UI_WORK_WIFI_UPDATE);
}

void ui_matter_config_update_cb(ui_matter_state_t state)
{
    portENTER_CRITICAL(&s_ui_work_mux);
    s_pending_matter_state = state;
    portEXIT_CRITICAL(&s_ui_work_mux);
    queue_ui_work(UI_WORK_MATTER_UPDATE);
}

void ui_matter_reload_request_cb(void)
{
    queue_ui_work(UI_WORK_RELOAD);
}

void ui_matter_device_progress_update_cb(void)
{
    queue_ui_work(UI_WORK_DEVICE_PROGRESS);
}

void ui_matter_device_render_retry_cb(void)
{
    queue_ui_work(UI_WORK_DEVICE_RENDER);
}

void ui_matter_show_lock_banner(const char *name, const char *state)
{
    portENTER_CRITICAL(&s_ui_work_mux);
    strlcpy(s_pending_banner_name, name ? name : "", sizeof(s_pending_banner_name));
    strlcpy(s_pending_banner_state, state ? state : "", sizeof(s_pending_banner_state));
    portEXIT_CRITICAL(&s_ui_work_mux);
    queue_ui_work(UI_WORK_LOCK_BANNER);
}

void ui_status_battery_update_request_cb(void)
{
    queue_ui_work(UI_WORK_BATTERY_UPDATE);
}

void ui_prepare_display_reconfigure_locked(void)
{
    if (s_banner_timer) {
        lv_timer_delete(s_banner_timer);
        s_banner_timer = NULL;
    }
    if (s_banner && lv_obj_is_valid(s_banner)) {
        lv_obj_delete(s_banner);
    }
    lv_obj_t *active = lv_screen_active();
    if (active && lv_obj_is_valid(active)) {
        lv_obj_clean(active);
    }
    s_banner = NULL;
    ui_status_wifi = NULL;
    ui_home_forget();
    ui_devices_forget();
    ui_detail_forget();
    ui_settings_forget();
}

void ui_restore_after_display_reconfigure_locked(ui_screen_t screen, uint64_t node_id, uint16_t endpoint_id)
{
    switch (screen) {
    case UI_SCREEN_SETTINGS:
        ui_show_settings_locked();
        return;
    case UI_SCREEN_DETAIL:
        bool found = false;
        matter_device_list_node_t node;
        found = devices_vm_get_device(node_id, endpoint_id, &node);
        if (found) {
            ui_show_detail_locked(node_id, endpoint_id);
            return;
        }
        break;
    case UI_SCREEN_DEVICES:
        if (matter_ctrl_is_provisioned()) {
            ui_show_devices_locked();
            return;
        }
        break;
    case UI_SCREEN_HOME:
    case UI_SCREEN_SPLASH:
    default:
        break;
    }
    ui_show_home_locked();
}
