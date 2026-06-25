#include "ui_internal.h"

#include "viewmodel/devices_view_model.h"
#include "app_matter_ctrl.h"
#include "icons.h"
#include "theme.h"

#include <stdio.h>
#include <string.h>

static lv_obj_t *s_screen;
static lv_obj_t *s_wifi;
static lv_obj_t *s_status;
static lv_obj_t *s_qr_panel;
static lv_obj_t *s_qr;
static lv_obj_t *s_qr_hint;
static devices_vm_snapshot_t s_snapshot;

static const char *state_text(void)
{
    const char *qr = matter_ctrl_get_qr_payload();
    switch (ui_state) {
    case UI_MATTER_EVT_WIFI_CONNECTING:
        return "Connecting to saved Wi-Fi";
    case UI_MATTER_EVT_PROVISIONING:
    case UI_MATTER_EVT_START_COMMISSION:
        return "Provisioning controller";
    case UI_MATTER_EVT_FAILED_COMMISSION:
        return "Setup failed, retry from phone app";
    case UI_MATTER_EVT_REFRESH:
    case UI_MATTER_EVT_COMMISSIONCOMPLETE:
        return matter_ctrl_is_provisioned() ? "Ready" : ((qr && qr[0]) ? "Scan QR to set up" : "Starting...");
    case UI_MATTER_EVT_LOADING:
    default:
        return matter_ctrl_is_provisioned() ? "Loading devices" : ((qr && qr[0]) ? "Scan QR to set up" : "Starting...");
    }
}

static void on_deleted(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == s_screen) {
        ui_home_forget();
    }
}

void ui_home_forget(void)
{
    s_screen = NULL;
    s_wifi = NULL;
    s_status = NULL;
    s_qr_panel = NULL;
    s_qr = NULL;
    s_qr_hint = NULL;
}

void ui_update_home_status(void)
{
    ui_update_status_wifi();
    ui_update_wifi_label(s_wifi);
    if (s_status && lv_obj_is_valid(s_status)) {
        char text[96];
        if (devices_vm_get_snapshot(&s_snapshot) && s_snapshot.device_count > 0) {
            snprintf(text, sizeof(text), "%u devices, %u online", (unsigned)s_snapshot.device_count,
                     (unsigned)s_snapshot.online_count);
        } else {
            snprintf(text, sizeof(text), "%s", state_text());
        }
        lv_label_set_text(s_status, text);
    }

    const char *qr = matter_ctrl_get_qr_payload();
    const bool has_qr = qr[0] != 0;
    if (s_qr && lv_obj_is_valid(s_qr)) {
        if (has_qr) {
            lv_qrcode_update(s_qr, qr, strlen(qr));
            lv_obj_remove_flag(s_qr, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_qr, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_qr_hint && lv_obj_is_valid(s_qr_hint)) {
        lv_label_set_text(s_qr_hint, "Scan with ESP RainMaker");
    }
    if (s_qr_panel && lv_obj_is_valid(s_qr_panel)) {
        (has_qr ? lv_obj_remove_flag : lv_obj_add_flag)(s_qr_panel, LV_OBJ_FLAG_HIDDEN);
    }
}

static void build_home(void)
{
    s_screen = lv_obj_create(NULL);
    lv_obj_add_event_cb(s_screen, on_deleted, LV_EVENT_DELETE, NULL);
    ui_theme_apply_root(s_screen);
    ui_theme_add_accent_strip(s_screen, UI_COLOR_ACCENT);
    ui_make_status_bar(s_screen, "Welcome");

    lv_obj_t *title = lv_label_create(s_screen);
    lv_label_set_text(title, "Welcome");
    lv_obj_set_style_text_color(title, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_48, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 116);

    lv_obj_t *subtitle = lv_label_create(s_screen);
    lv_label_set_text(subtitle, "Set up this Matter controller with ESP RainMaker.");
    ui_theme_style_subtitle(subtitle);
    lv_obj_set_width(subtitle, 560);
    lv_obj_align_to(subtitle, title, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 8);

    lv_obj_t *prov = lv_obj_create(s_screen);
    lv_obj_set_size(prov, 520, 220);
    lv_obj_align(prov, LV_ALIGN_BOTTOM_LEFT, 0, -96);
    ui_theme_style_muted_tile_static(prov, UI_COLOR_ACCENT);
    lv_obj_remove_flag(prov, LV_OBJ_FLAG_SCROLLABLE);

    s_wifi = lv_label_create(prov);
    lv_obj_set_style_text_font(s_wifi, UI_ICON_FONT_L, 0);
    lv_obj_align(s_wifi, LV_ALIGN_TOP_RIGHT, 0, 0);
    ui_update_wifi_label(s_wifi);

    ui_add_text(prov, "Controller", &lv_font_montserrat_24, UI_COLOR_TEXT, LV_ALIGN_TOP_LEFT, 0, 4, 300);
    s_status = lv_label_create(prov);
    lv_obj_set_style_text_color(s_status, UI_COLOR_TEXT_DIM, 0);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_20, 0);
    lv_obj_set_width(s_status, 380);
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    s_qr_panel = lv_obj_create(s_screen);
    lv_obj_set_size(s_qr_panel, 360, 420);
    lv_obj_align(s_qr_panel, LV_ALIGN_RIGHT_MID, -64, 42);
    lv_obj_set_style_bg_color(s_qr_panel, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_qr_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_qr_panel, 28, 0);
    lv_obj_set_style_pad_all(s_qr_panel, 24, 0);
    lv_obj_remove_flag(s_qr_panel, LV_OBJ_FLAG_SCROLLABLE);

    s_qr = lv_qrcode_create(s_qr_panel);
    lv_qrcode_set_size(s_qr, 300);
    lv_qrcode_set_dark_color(s_qr, lv_color_black());
    lv_qrcode_set_light_color(s_qr, lv_color_white());
    lv_obj_align(s_qr, LV_ALIGN_TOP_MID, 0, 0);

    s_qr_hint = lv_label_create(s_qr_panel);
    lv_obj_set_style_text_font(s_qr_hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_qr_hint, UI_COLOR_BG_TOP, 0);
    lv_obj_set_width(s_qr_hint, LV_PCT(100));
    lv_obj_set_style_text_align(s_qr_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_qr_hint, LV_ALIGN_BOTTOM_MID, 0, 0);
}

void ui_show_home_locked(void)
{
    ui_screen_id = UI_SCREEN_HOME;
    if (!s_screen || !lv_obj_is_valid(s_screen)) {
        build_home();
    }
    ui_update_home_status();
    ui_load_screen(s_screen);
}
