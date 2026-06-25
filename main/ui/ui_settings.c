#include "ui_internal.h"

#include "viewmodel/devices_view_model.h"
#include "app_matter_ctrl.h"
#include "icons.h"
#include "theme.h"
#include "ui_platform.h"

#include <esp_check.h>
#include <esp_log.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char *TAG = "ui_settings";

static lv_obj_t *s_reload_btn;
static lv_obj_t *s_brightness_minus;
static lv_obj_t *s_brightness_plus;
static bool s_reload_state_valid;
static bool s_reload_enabled;
static bool s_reload_failed;
static bool s_reload_request_pending;
static bool s_display_flip_pending;

void ui_settings_forget(void)
{
    s_reload_btn = NULL;
    s_brightness_minus = NULL;
    s_brightness_plus = NULL;
    s_reload_state_valid = false;
    s_reload_failed = false;
    s_reload_request_pending = false;
}

void ui_settings_update_reload_locked(void)
{
    if (!s_reload_btn || !lv_obj_is_valid(s_reload_btn)) {
        return;
    }

    devices_vm_snapshot_t snapshot;
    const bool have_snapshot = devices_vm_get_status(&snapshot);
    if (have_snapshot && !devices_vm_state_reload_enabled(snapshot.state)) {
        s_reload_request_pending = false;
    }
    const bool enabled = have_snapshot && devices_vm_state_reload_enabled(snapshot.state) && !s_reload_request_pending;
    const bool failed = enabled && devices_vm_state_reload_failed(snapshot.state);
    if (s_reload_state_valid && s_reload_enabled == enabled && s_reload_failed == failed) {
        return;
    }
    s_reload_state_valid = true;
    s_reload_enabled = enabled;
    s_reload_failed = failed;

    lv_obj_t *label = lv_obj_get_child(s_reload_btn, 0);
    if (label) {
        lv_label_set_text(label, failed ? "Retry" : "Reload");
    }
    if (enabled) {
        lv_obj_add_flag(s_reload_btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_state(s_reload_btn, LV_STATE_DISABLED);
        ui_theme_style_button(s_reload_btn, false);
        if (failed) {
            lv_obj_set_style_border_color(s_reload_btn, lv_color_hex(0xFFB347), 0);
        }
        lv_obj_set_style_opa(s_reload_btn, LV_OPA_COVER, 0);
        if (label) {
            lv_obj_set_style_text_color(label, failed ? lv_color_hex(0xFFD08A) : UI_COLOR_TEXT, 0);
        }
    } else {
        lv_obj_remove_flag(s_reload_btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_state(s_reload_btn, LV_STATE_DISABLED);
        lv_obj_remove_state(s_reload_btn, LV_STATE_PRESSED | LV_STATE_USER_1);
        lv_obj_set_style_bg_color(s_reload_btn, UI_COLOR_BG_TOP, 0);
        lv_obj_set_style_opa(s_reload_btn, LV_OPA_40, 0);
        if (label) {
            lv_obj_set_style_text_color(label, UI_COLOR_TEXT_FAINT, 0);
        }
    }
}

static void on_reload_clicked(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    devices_vm_snapshot_t snapshot;
    const bool have_snapshot = devices_vm_get_status(&snapshot);
    if (!have_snapshot || !devices_vm_state_reload_enabled(snapshot.state)) {
        return;
    }
    s_reload_request_pending = true;
    ui_settings_update_reload_locked();
    ui_matter_reload_request_cb();
}

static void on_modal_cancel(lv_event_t *e)
{
    lv_obj_t *overlay = (lv_obj_t *)lv_event_get_user_data(e);
    if (overlay) {
        lv_obj_delete_async(overlay);
    }
}

static void on_reset_device_confirmed(lv_event_t *e)
{
    lv_obj_t *overlay = (lv_obj_t *)lv_event_get_user_data(e);
    if (overlay) {
        lv_obj_delete_async(overlay);
    }
    factory_reset();
}

static void show_reset_confirm_modal(void)
{
    lv_obj_t *overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_70, 0);
    lv_obj_set_style_border_width(overlay, 0, 0);
    lv_obj_set_style_pad_all(overlay, 0, 0);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_set_size(card, 620, 330);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, UI_COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 24, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, UI_COLOR_BORDER_DIM, 0);
    lv_obj_set_style_pad_all(card, 32, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(card, 16, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, "Reset device?");
    lv_obj_set_style_text_color(title, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);

    lv_obj_t *body = lv_label_create(card);
    lv_label_set_text(body,
                      "This will erase Wi-Fi, RainMaker data, Matter controller data, and secure certificate storage. You will need to provision again.");
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_style_text_color(body, UI_COLOR_TEXT_DIM, 0);
    lv_obj_set_style_text_font(body, &lv_font_montserrat_24, 0);

    lv_obj_t *spacer = lv_obj_create(card);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_height(spacer, 1);
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 64);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 16, 0);

    lv_obj_t *cancel = lv_button_create(row);
    lv_obj_set_size(cancel, 160, 56);
    ui_theme_style_button(cancel, false);
    lv_obj_add_event_cb(cancel, on_modal_cancel, LV_EVENT_CLICKED, overlay);
    ui_add_text(cancel, "Cancel", &lv_font_montserrat_24, UI_COLOR_TEXT, LV_ALIGN_CENTER, 0, 0, 0);

    lv_obj_t *confirm = lv_button_create(row);
    lv_obj_set_size(confirm, 200, 56);
    ui_theme_style_button(confirm, false);
    lv_obj_set_style_border_color(confirm, lv_color_hex(0xFF6B6B), 0);
    lv_obj_add_event_cb(confirm, on_reset_device_confirmed, LV_EVENT_CLICKED, overlay);
    ui_add_text(confirm, "Reset", &lv_font_montserrat_24, lv_color_hex(0xFFB4B4), LV_ALIGN_CENTER, 0, 0, 0);
}

static void on_reset_device_prompt(lv_event_t *e)
{
    (void)e;
    show_reset_confirm_modal();
}

static void update_brightness_buttons(void)
{
    const int brightness = ui_platform_brightness_get();
    if (s_brightness_minus && lv_obj_is_valid(s_brightness_minus)) {
        lv_obj_t *label = lv_obj_get_child(s_brightness_minus, 0);
        if (brightness <= UI_PLATFORM_BRIGHTNESS_MIN) {
            lv_obj_add_state(s_brightness_minus, LV_STATE_DISABLED);
            lv_obj_set_style_bg_color(s_brightness_minus, UI_COLOR_BG_TOP, 0);
            lv_obj_set_style_opa(s_brightness_minus, LV_OPA_40, 0);
            if (label) {
                lv_obj_set_style_text_color(label, UI_COLOR_TEXT_FAINT, 0);
            }
        } else {
            lv_obj_remove_state(s_brightness_minus, LV_STATE_DISABLED);
            ui_theme_style_button(s_brightness_minus, false);
            lv_obj_set_style_opa(s_brightness_minus, LV_OPA_COVER, 0);
            if (label) {
                lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
            }
        }
    }
    if (s_brightness_plus && lv_obj_is_valid(s_brightness_plus)) {
        lv_obj_t *label = lv_obj_get_child(s_brightness_plus, 0);
        if (brightness >= UI_PLATFORM_BRIGHTNESS_MAX) {
            lv_obj_add_state(s_brightness_plus, LV_STATE_DISABLED);
            lv_obj_set_style_bg_color(s_brightness_plus, UI_COLOR_BG_TOP, 0);
            lv_obj_set_style_opa(s_brightness_plus, LV_OPA_40, 0);
            if (label) {
                lv_obj_set_style_text_color(label, UI_COLOR_TEXT_FAINT, 0);
            }
        } else {
            lv_obj_remove_state(s_brightness_plus, LV_STATE_DISABLED);
            ui_theme_style_button(s_brightness_plus, false);
            lv_obj_set_style_opa(s_brightness_plus, LV_OPA_COVER, 0);
            if (label) {
                lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
            }
        }
    }
}

static void on_brightness_step_clicked(lv_event_t *e)
{
    const int direction = (int)(intptr_t)lv_event_get_user_data(e);
    const int value = ui_platform_brightness_get() + direction * UI_PLATFORM_BRIGHTNESS_STEP;
    ESP_ERROR_CHECK_WITHOUT_ABORT(ui_platform_brightness_set(value));
    update_brightness_buttons();
}

static void display_flip_task(void *arg)
{
    const bool flipped = (bool)(intptr_t)arg;
    const ui_screen_t screen = ui_screen_id;
    const uint64_t node_id = ui_detail_node_id;
    const uint16_t endpoint_id = ui_detail_endpoint_id;

    esp_err_t err = ui_platform_display_reconfigure_begin();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to pause display for flip: %s", esp_err_to_name(err));
        s_display_flip_pending = false;
        vTaskDelete(NULL);
        return;
    }

    ui_acquire();
    ui_prepare_display_reconfigure_locked();
    ui_release();

    err = ui_platform_display_flip_set(flipped);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to flip display: %s", esp_err_to_name(err));
    }

    ui_acquire();
    ui_restore_after_display_reconfigure_locked(screen, node_id, endpoint_id);
    ui_release();

    ESP_ERROR_CHECK_WITHOUT_ABORT(ui_platform_display_reconfigure_end());
    s_display_flip_pending = false;
    vTaskDelete(NULL);
}

static void on_display_flip_clicked(lv_event_t *e)
{
    (void)e;
    if (s_display_flip_pending) {
        return;
    }
    s_display_flip_pending = true;
    if (xTaskCreate(display_flip_task, "display_flip", 6144, (void *)(intptr_t)!ui_platform_display_is_flipped(), 4,
                    NULL) != pdPASS) {
        s_display_flip_pending = false;
        ESP_LOGE(TAG, "Failed to create display flip task");
    }
}

void ui_show_settings_locked(void)
{
    ui_screen_id = UI_SCREEN_SETTINGS;
    s_reload_btn = NULL;
    s_brightness_minus = NULL;
    s_brightness_plus = NULL;
    s_reload_state_valid = false;

    lv_obj_t *scr = lv_obj_create(NULL);
    ui_theme_apply_root(scr);
    ui_theme_add_accent_strip(scr, UI_COLOR_ACCENT);
    ui_make_status_bar(scr, "Settings");
    ui_make_back_btn(scr, ui_go_back);
    ui_add_text(scr, "Settings", &lv_font_montserrat_48, UI_COLOR_TEXT, LV_ALIGN_TOP_LEFT, 200, 88, 0);

    lv_obj_t *list = lv_obj_create(scr);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, LV_PCT(100), 470);
    lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(list, 16, 0);
    lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *reload_row = ui_make_row(list, 96);
    ui_add_row_label(reload_row, "Matter Devices");
    ui_add_spacer(reload_row);
    s_reload_btn = ui_add_segment_button(reload_row, "Reload", false, on_reload_clicked, NULL);
    lv_obj_set_width(s_reload_btn, 180);
    ui_settings_update_reload_locked();

    lv_obj_t *brightness_row = ui_make_row(list, 96);
    ui_add_row_label(brightness_row, "Backlight");
    ui_add_spacer(brightness_row);
    s_brightness_minus = ui_add_segment_button(brightness_row, "-", false, on_brightness_step_clicked,
                                               (void *)(intptr_t) -1);
    lv_obj_set_width(s_brightness_minus, 80);
    lv_obj_set_style_text_font(lv_obj_get_child(s_brightness_minus, 0), &lv_font_montserrat_48, 0);
    s_brightness_plus = ui_add_segment_button(brightness_row, "+", false, on_brightness_step_clicked,
                                              (void *)(intptr_t)1);
    lv_obj_set_width(s_brightness_plus, 80);
    lv_obj_set_style_text_font(lv_obj_get_child(s_brightness_plus, 0), &lv_font_montserrat_48, 0);
    update_brightness_buttons();

    lv_obj_t *flip_row = ui_make_row(list, 96);
    ui_add_row_label(flip_row, "Flip Display");
    ui_add_spacer(flip_row);
    lv_obj_t *flip = ui_add_segment_button(flip_row, ICON_REFRESH, false, on_display_flip_clicked, NULL);
    lv_obj_set_width(flip, 80);
    lv_obj_set_style_text_font(lv_obj_get_child(flip, 0), UI_ICON_FONT_M, 0);

    lv_obj_t *reset_row = ui_make_row(list, 96);
    ui_add_row_label(reset_row, "Setup");
    ui_add_spacer(reset_row);
    lv_obj_t *reset_device = ui_add_segment_button(reset_row, "Reset Device", false, on_reset_device_prompt, NULL);
    lv_obj_set_width(reset_device, 220);
    ui_load_screen(scr);
}
