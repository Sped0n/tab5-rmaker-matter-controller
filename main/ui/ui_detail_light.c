#include "ui_internal.h"

#include "devices/light.h"
#include "devices/onoff.h"
#include "theme.h"

#include <esp_check.h>
#include <stdio.h>
#include <stdlib.h>

typedef enum {
    LIGHT_CONTROL_BRIGHTNESS,
    LIGHT_CONTROL_CCT,
    LIGHT_CONTROL_HUE,
    LIGHT_CONTROL_SATURATION,
} light_control_t;

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    light_control_t control;
    lv_obj_t *value_label;
    int32_t committed_value;
} light_slider_ctx_t;

static lv_obj_t *s_power_switch;
static lv_obj_t *s_brightness_slider;
static lv_obj_t *s_cct_slider;
static lv_obj_t *s_hue_slider;
static lv_obj_t *s_saturation_slider;
static light_slider_ctx_t *s_brightness_ctx;
static light_slider_ctx_t *s_cct_ctx;
static light_slider_ctx_t *s_hue_ctx;
static light_slider_ctx_t *s_saturation_ctx;
static lv_grad_dsc_t s_saturation_grad;
static bool s_updating_light_controls;

static void on_toggle(lv_event_t *e)
{
    if (s_updating_light_controls) {
        return;
    }
    ui_tile_ctx_t *ctx = (ui_tile_ctx_t *)lv_event_get_user_data(e);
    if (ctx) {
        const bool desired_on = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
        ctx->onoff = desired_on;
        ESP_ERROR_CHECK_WITHOUT_ABORT(matter_onoff_set(ctx->node_id, ctx->endpoint_id, desired_on));
    }
}

static void light_slider_ctx_free(lv_event_t *e)
{
    light_slider_ctx_t *ctx = (light_slider_ctx_t *)lv_event_get_user_data(e);
    if (ctx == s_brightness_ctx) {
        s_brightness_ctx = NULL;
    } else if (ctx == s_cct_ctx) {
        s_cct_ctx = NULL;
    } else if (ctx == s_hue_ctx) {
        s_hue_ctx = NULL;
    } else if (ctx == s_saturation_ctx) {
        s_saturation_ctx = NULL;
    }
    free(ctx);
}

void ui_detail_light_forget(void)
{
    s_power_switch = NULL;
    s_brightness_slider = NULL;
    s_cct_slider = NULL;
    s_hue_slider = NULL;
    s_saturation_slider = NULL;
    s_brightness_ctx = NULL;
    s_cct_ctx = NULL;
    s_hue_ctx = NULL;
    s_saturation_ctx = NULL;
    s_updating_light_controls = false;
}

static uint8_t level_to_percent(uint8_t level)
{
    return (uint8_t)((level * 100 + 127) / 254);
}

static uint16_t mireds_to_kelvin(uint16_t mireds)
{
    return mireds ? (uint16_t)(1000000UL / mireds) : 4000;
}

static int32_t clamp_i32(int32_t value, int32_t min, int32_t max)
{
    if (value < min) {
        return min;
    }
    if (value > max) {
        return max;
    }
    return value;
}

static uint16_t hue_to_degrees(uint8_t hue)
{
    return (uint16_t)((hue * 360 + 127) / 254);
}

static void apply_saturation_hue(lv_obj_t *slider, int32_t hue_degrees)
{
    if (!slider || !lv_obj_is_valid(slider)) {
        return;
    }
    if (hue_degrees < 0) {
        hue_degrees = 0;
    } else if (hue_degrees > 360) {
        hue_degrees = 360;
    }

    const lv_color_t hue = lv_color_hsv_to_rgb((uint16_t)hue_degrees, 100, 100);
    s_saturation_grad = (lv_grad_dsc_t) {
        .stops = {
            { .color = { .red = 0x80, .green = 0x80, .blue = 0x80 }, .opa = LV_OPA_COVER, .frac = 0 },
            { .color = hue, .opa = LV_OPA_COVER, .frac = 255 },
        },
        .stops_count = 2,
        .dir = LV_GRAD_DIR_HOR,
    };
    lv_obj_set_style_bg_grad(slider, &s_saturation_grad, LV_PART_MAIN);
    lv_obj_invalidate(slider);
}

static void update_light_slider_label(light_slider_ctx_t *ctx, int32_t value)
{
    if (!ctx || !ctx->value_label || !lv_obj_is_valid(ctx->value_label)) {
        return;
    }
    char text[24];
    switch (ctx->control) {
    case LIGHT_CONTROL_CCT:
        snprintf(text, sizeof(text), "%ld K", (long)value);
        break;
    case LIGHT_CONTROL_HUE:
        snprintf(text, sizeof(text), "%ld deg", (long)value);
        break;
    default:
        snprintf(text, sizeof(text), "%ld %%", (long)value);
        break;
    }
    lv_label_set_text(ctx->value_label, text);
}

static void on_light_slider_event(lv_event_t *e)
{
    light_slider_ctx_t *ctx = (light_slider_ctx_t *)lv_event_get_user_data(e);
    lv_obj_t *slider = lv_event_get_current_target_obj(e);
    if (!ctx || !slider) {
        return;
    }

    int32_t value = lv_slider_get_value(slider);
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
        update_light_slider_label(ctx, value);
        if (ctx->control == LIGHT_CONTROL_HUE) {
            apply_saturation_hue(s_saturation_slider, value);
        }
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_RELEASED || value == ctx->committed_value) {
        return;
    }
    ctx->committed_value = value;
    if (ctx->control == LIGHT_CONTROL_HUE) {
        apply_saturation_hue(s_saturation_slider, value);
    }

    switch (ctx->control) {
    case LIGHT_CONTROL_BRIGHTNESS:
        ESP_ERROR_CHECK_WITHOUT_ABORT(matter_light_set_brightness(ctx->node_id, ctx->endpoint_id, (uint8_t)value));
        break;
    case LIGHT_CONTROL_CCT:
        ESP_ERROR_CHECK_WITHOUT_ABORT(matter_light_set_cct_kelvin(ctx->node_id, ctx->endpoint_id, (uint16_t)value));
        break;
    case LIGHT_CONTROL_HUE:
        ESP_ERROR_CHECK_WITHOUT_ABORT(matter_light_set_hue_degrees(ctx->node_id, ctx->endpoint_id, (uint16_t)value));
        break;
    case LIGHT_CONTROL_SATURATION:
        ESP_ERROR_CHECK_WITHOUT_ABORT(matter_light_set_saturation(ctx->node_id, ctx->endpoint_id, (uint8_t)value));
        break;
    }
}

static void add_light_power_pill(lv_obj_t *parent, const matter_device_list_node_t *node)
{
    ui_tile_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return;
    }
    ctx->node_id = node->node_id;
    ctx->endpoint_id = node->endpoint_id;
    ctx->onoff = node->state.light.onoff;

    lv_obj_t *pill = lv_switch_create(parent);
    s_power_switch = pill;
    lv_obj_set_size(pill, 80, 44);
    if (node->state.light.onoff) {
        lv_obj_add_state(pill, LV_STATE_CHECKED);
    }
    if (node->is_online) {
        lv_obj_add_event_cb(pill, on_toggle, LV_EVENT_VALUE_CHANGED, ctx);
    } else {
        lv_obj_add_state(pill, LV_STATE_DISABLED);
    }
    lv_obj_add_event_cb(pill, ui_tile_ctx_free, LV_EVENT_DELETE, ctx);
}

static void add_light_slider_row(lv_obj_t *parent, const char *name, int32_t min, int32_t max, int32_t value,
                                 ui_slider_kind_t kind, light_control_t control, const matter_device_list_node_t *node,
                                 int32_t hue_context)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 80);
    lv_obj_set_style_bg_color(row, UI_COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 16, 0);
    lv_obj_set_style_pad_hor(row, 24, 0);
    lv_obj_set_style_pad_ver(row, 12, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, name);
    lv_obj_set_width(label, 280);
    lv_obj_set_style_text_color(label, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);

    lv_obj_t *slider = lv_slider_create(row);
    lv_obj_set_flex_grow(slider, 1);
    lv_slider_set_range(slider, min, max);
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    ui_theme_style_gradient_slider(slider, kind);
    if (kind == UI_SLIDER_KIND_SATURATION) {
        s_saturation_slider = slider;
        apply_saturation_hue(slider, hue_context);
    }
    lv_obj_set_ext_click_area(slider, 24);

    lv_obj_t *value_label = lv_label_create(row);
    lv_obj_set_width(value_label, 92);
    lv_obj_set_style_text_color(value_label, UI_COLOR_TEXT_DIM, 0);
    lv_obj_set_style_text_font(value_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_align(value_label, LV_TEXT_ALIGN_RIGHT, 0);

    light_slider_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx) {
        ctx->node_id = node->node_id;
        ctx->endpoint_id = node->endpoint_id;
        ctx->control = control;
        ctx->value_label = value_label;
        ctx->committed_value = value;
        update_light_slider_label(ctx, value);
        switch (control) {
        case LIGHT_CONTROL_BRIGHTNESS:
            s_brightness_slider = slider;
            s_brightness_ctx = ctx;
            break;
        case LIGHT_CONTROL_CCT:
            s_cct_slider = slider;
            s_cct_ctx = ctx;
            break;
        case LIGHT_CONTROL_HUE:
            s_hue_slider = slider;
            s_hue_ctx = ctx;
            break;
        case LIGHT_CONTROL_SATURATION:
            s_saturation_slider = slider;
            s_saturation_ctx = ctx;
            break;
        }
        lv_obj_add_event_cb(slider, on_light_slider_event, LV_EVENT_VALUE_CHANGED, ctx);
        lv_obj_add_event_cb(slider, on_light_slider_event, LV_EVENT_RELEASED, ctx);
        lv_obj_add_event_cb(slider, light_slider_ctx_free, LV_EVENT_DELETE, ctx);
    }
    if (!node->is_online) {
        lv_obj_add_state(slider, LV_STATE_DISABLED);
    }
}

void ui_detail_add_light_controls(lv_obj_t *scr, const matter_device_list_node_t *node)
{
    ui_detail_light_forget();

    lv_obj_t *controls = lv_obj_create(scr);
    lv_obj_remove_style_all(controls);
    lv_obj_set_size(controls, LV_PCT(100), LV_PCT(70));
    lv_obj_align(controls, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(controls, 12, 0);
    lv_obj_remove_flag(controls, LV_OBJ_FLAG_SCROLLABLE);

    int32_t brightness = level_to_percent(node->state.light.level);
    int32_t cct = mireds_to_kelvin(node->state.light.cct_mireds);
    cct = clamp_i32(cct, 2700, 6500);
    int32_t hue = hue_to_degrees(node->state.light.hue);
    int32_t saturation = level_to_percent(node->state.light.saturation);

    lv_obj_t *power_row = ui_make_row(controls, 80);
    ui_add_row_label(power_row, "Power");
    ui_add_spacer(power_row);
    add_light_power_pill(power_row, node);
    add_light_slider_row(controls, "Brightness", 0, 100, brightness, UI_SLIDER_KIND_BRIGHTNESS,
                         LIGHT_CONTROL_BRIGHTNESS, node, hue);
    add_light_slider_row(controls, "CCT", 2700, 6500, cct, UI_SLIDER_KIND_CCT, LIGHT_CONTROL_CCT, node, hue);
    add_light_slider_row(controls, "Hue", 0, 360, hue, UI_SLIDER_KIND_HUE, LIGHT_CONTROL_HUE, node, hue);
    add_light_slider_row(controls, "Saturation", 0, 100, saturation, UI_SLIDER_KIND_SATURATION,
                         LIGHT_CONTROL_SATURATION, node, hue);
}

static void update_slider(lv_obj_t *slider, light_slider_ctx_t *ctx, int32_t value, bool enabled)
{
    if (!slider || !ctx || !lv_obj_is_valid(slider)) {
        return;
    }
    ctx->committed_value = value;
    if (enabled) {
        lv_obj_remove_state(slider, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(slider, LV_STATE_DISABLED);
    }
    if (lv_obj_has_state(slider, LV_STATE_PRESSED)) {
        return;
    }
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    update_light_slider_label(ctx, value);
}

void ui_detail_update_light_controls(const matter_device_list_node_t *node)
{
    if (!node || node->device_type != MATTER_DEVICE_LIGHT) {
        return;
    }

    const bool enabled = node->is_online;
    s_updating_light_controls = true;
    if (s_power_switch && lv_obj_is_valid(s_power_switch)) {
        if (node->state.light.onoff) {
            lv_obj_add_state(s_power_switch, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(s_power_switch, LV_STATE_CHECKED);
        }
        if (enabled) {
            lv_obj_remove_state(s_power_switch, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(s_power_switch, LV_STATE_DISABLED);
        }
    }
    s_updating_light_controls = false;

    const int32_t brightness = level_to_percent(node->state.light.level);
    int32_t cct = mireds_to_kelvin(node->state.light.cct_mireds);
    cct = clamp_i32(cct, 2700, 6500);
    const int32_t hue = hue_to_degrees(node->state.light.hue);
    const int32_t saturation = level_to_percent(node->state.light.saturation);

    update_slider(s_brightness_slider, s_brightness_ctx, brightness, enabled);
    update_slider(s_cct_slider, s_cct_ctx, cct, enabled);
    update_slider(s_hue_slider, s_hue_ctx, hue, enabled);
    update_slider(s_saturation_slider, s_saturation_ctx, saturation, enabled);
    if (!s_hue_slider || !lv_obj_is_valid(s_hue_slider) || !lv_obj_has_state(s_hue_slider, LV_STATE_PRESSED)) {
        apply_saturation_hue(s_saturation_slider, hue);
    }
}
