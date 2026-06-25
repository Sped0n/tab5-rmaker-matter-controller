#include "ui_internal.h"

#include "devices/rvc.h"
#include "theme.h"

#include <esp_check.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RVC_OP_STOPPED        0x00
#define RVC_OP_RUNNING        0x01
#define RVC_OP_PAUSED         0x02
#define RVC_OP_SEEKING_DOCK   0x40
#define RVC_OP_CHARGING       0x41
#define RVC_OP_DOCKED         0x42
#define RVC_OP_EMPTYING_BIN   0x43
#define RVC_OP_CLEANING_MOP   0x44
#define RVC_OP_FILLING_TANK   0x45
#define RVC_OP_UPDATING_MAPS  0x46

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    matter_ctrl_rvc_action_t action;
} rvc_action_ctx_t;

typedef struct {
    uint64_t node_id;
    uint16_t endpoint_id;
    uint8_t mode_count;
    uint8_t modes[RVC_MAX_CLEAN_MODES];
    lv_obj_t *tag_label;
    char tag_texts[RVC_MAX_CLEAN_MODES][160];
} rvc_clean_mode_ctx_t;

static lv_obj_t *s_primary_btn;
static lv_obj_t *s_primary_label;
static rvc_action_ctx_t *s_primary_ctx;
static lv_obj_t *s_home_btn;
static rvc_action_ctx_t *s_home_ctx;
static lv_obj_t *s_clean_dropdown;
static rvc_clean_mode_ctx_t *s_clean_ctx;

void ui_detail_rvc_forget(void)
{
    s_primary_btn = NULL;
    s_primary_label = NULL;
    s_primary_ctx = NULL;
    s_home_btn = NULL;
    s_home_ctx = NULL;
    s_clean_dropdown = NULL;
    s_clean_ctx = NULL;
}

static bool rvc_action_enabled(const matter_device_list_node_t *node, matter_ctrl_rvc_action_t action)
{
    if (!node || !node->is_online) {
        return false;
    }
    switch (action) {
    case MATTER_CTRL_RVC_START:
        if (node->state.rvc.start_mode == MATTER_RVC_MODE_UNKNOWN) {
            return false;
        }
        return node->state.rvc.operational_state == RVC_OP_STOPPED ||
               node->state.rvc.operational_state == RVC_OP_CHARGING || node->state.rvc.operational_state == RVC_OP_DOCKED;
    case MATTER_CTRL_RVC_PAUSE:
        return node->state.rvc.operational_state == RVC_OP_RUNNING ||
               node->state.rvc.operational_state == RVC_OP_CLEANING_MOP;
    case MATTER_CTRL_RVC_RESUME:
        return node->state.rvc.operational_state == RVC_OP_PAUSED;
    case MATTER_CTRL_RVC_GO_HOME:
        return node->state.rvc.operational_state == RVC_OP_STOPPED || node->state.rvc.operational_state == RVC_OP_RUNNING ||
               node->state.rvc.operational_state == RVC_OP_PAUSED;
    default:
        return false;
    }
}

static void rvc_action_ctx_free(lv_event_t *e)
{
    rvc_action_ctx_t *ctx = (rvc_action_ctx_t *)lv_event_get_user_data(e);
    if (ctx == s_primary_ctx) {
        s_primary_ctx = NULL;
    } else if (ctx == s_home_ctx) {
        s_home_ctx = NULL;
    }
    free(ctx);
}

static void rvc_clean_mode_ctx_free(lv_event_t *e)
{
    rvc_clean_mode_ctx_t *ctx = (rvc_clean_mode_ctx_t *)lv_event_get_user_data(e);
    if (ctx == s_clean_ctx) {
        s_clean_ctx = NULL;
    }
    free(ctx);
}

static void on_rvc_action_clicked(lv_event_t *e)
{
    rvc_action_ctx_t *ctx = (rvc_action_ctx_t *)lv_event_get_user_data(e);
    if (ctx) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(matter_rvc_send_action(ctx->node_id, ctx->endpoint_id, ctx->action));
    }
}

static void on_rvc_clean_mode_changed(lv_event_t *e)
{
    rvc_clean_mode_ctx_t *ctx = (rvc_clean_mode_ctx_t *)lv_event_get_user_data(e);
    lv_obj_t *dropdown = lv_event_get_target_obj(e);
    if (ctx && dropdown) {
        uint16_t selected = lv_dropdown_get_selected(dropdown);
        if (selected < ctx->mode_count) {
            if (ctx->tag_label && lv_obj_is_valid(ctx->tag_label)) {
                lv_label_set_text(ctx->tag_label, ctx->tag_texts[selected]);
            }
            ESP_ERROR_CHECK_WITHOUT_ABORT(matter_rvc_set_clean_mode(ctx->node_id, ctx->endpoint_id,
                                                                    ctx->modes[selected]));
        }
    }
}

static lv_obj_t *add_rvc_button(lv_obj_t *row, const char *text, const matter_device_list_node_t *node,
                                matter_ctrl_rvc_action_t action, rvc_action_ctx_t **out_ctx)
{
    rvc_action_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return NULL;
    }
    ctx->node_id = node->node_id;
    ctx->endpoint_id = node->endpoint_id;
    ctx->action = action;

    const bool enabled = rvc_action_enabled(node, action);
    lv_obj_t *btn = ui_add_segment_button(row, text, false, on_rvc_action_clicked, ctx);
    lv_obj_set_size(btn, 156, 60);
    if (!enabled) {
        lv_obj_add_state(btn, LV_STATE_DISABLED);
    }
    lv_obj_add_event_cb(btn, rvc_action_ctx_free, LV_EVENT_DELETE, ctx);
    if (out_ctx) {
        *out_ctx = ctx;
    }
    return btn;
}

static matter_ctrl_rvc_action_t rvc_primary_action(const matter_device_list_node_t *node)
{
    if (!node) {
        return MATTER_CTRL_RVC_START;
    }
    if (node->state.rvc.operational_state == RVC_OP_RUNNING ||
            node->state.rvc.operational_state == RVC_OP_CLEANING_MOP) {
        return MATTER_CTRL_RVC_PAUSE;
    }
    if (node->state.rvc.operational_state == RVC_OP_PAUSED) {
        return MATTER_CTRL_RVC_RESUME;
    }
    return MATTER_CTRL_RVC_START;
}

static const char *rvc_primary_label(matter_ctrl_rvc_action_t action)
{
    switch (action) {
    case MATTER_CTRL_RVC_PAUSE: return "Pause";
    case MATTER_CTRL_RVC_RESUME: return "Resume";
    default: return "Clean";
    }
}

static const char *rvc_clean_mode_tag_label(uint16_t tag)
{
    switch (tag) {
    case 0x0000: return "Auto";
    case 0x0001: return "Quick";
    case 0x0002: return "Quiet";
    case 0x0003: return "Low Noise";
    case 0x0004: return "Low Energy";
    case 0x0005: return "Vacation";
    case 0x0006: return "Min";
    case 0x0007: return "Max";
    case 0x0008: return "Night";
    case 0x0009: return "Day";
    case 0x4000: return "Deep Clean";
    case 0x4001: return "Vacuum";
    case 0x4002: return "Mop";
    case 0x4003: return "Vacuum and Mop";
    default: return NULL;
    }
}

static void append_text(char *buf, size_t len, const char *text)
{
    size_t used = strlen(buf);
    if (used >= len) {
        return;
    }
    snprintf(buf + used, len - used, "%s", text);
}

static void append_clean_mode_option(char *options, size_t len, const rvc_clean_mode_t *mode)
{
    char label[RVC_MODE_LABEL_LEN];
    snprintf(label, sizeof(label), "%s", mode->label[0] ? mode->label : "Clean mode");
    for (size_t i = 0; label[i] != '\0'; ++i) {
        if (label[i] == '\n' || label[i] == '\r') {
            label[i] = ' ';
        }
    }
    if (options[0]) {
        append_text(options, len, "\n");
    }
    append_text(options, len, label);
}

static void format_clean_mode_tags(const rvc_clean_mode_t *mode, char *buf, size_t len);

static size_t fill_clean_mode_options(rvc_clean_mode_ctx_t *ctx, const matter_device_list_node_t *node,
                                      const rvc_clean_mode_t *clean_modes, size_t count, char *options,
                                      size_t options_len)
{
    size_t selected = 0;
    ctx->mode_count = 0;
    memset(ctx->modes, 0, sizeof(ctx->modes));
    memset(ctx->tag_texts, 0, sizeof(ctx->tag_texts));
    if (options && options_len > 0) {
        options[0] = '\0';
    }
    for (size_t i = 0; i < count && i < RVC_MAX_CLEAN_MODES; ++i) {
        const rvc_clean_mode_t *mode = &clean_modes[i];
        ctx->modes[ctx->mode_count++] = mode->mode;
        format_clean_mode_tags(mode, ctx->tag_texts[i], sizeof(ctx->tag_texts[i]));
        if (options) {
            append_clean_mode_option(options, options_len, mode);
        }
        if (node->state.rvc.clean_mode == mode->mode) {
            selected = i;
        }
    }
    return selected;
}

static void format_clean_mode_tags(const rvc_clean_mode_t *mode, char *buf, size_t len)
{
    if (!buf || len == 0) {
        return;
    }
    if (!mode || mode->tag_count == 0) {
        snprintf(buf, len, "Tags: none");
        return;
    }

    snprintf(buf, len, "Tags: ");
    for (uint8_t i = 0; i < mode->tag_count; ++i) {
        char fallback[16];
        const char *label = rvc_clean_mode_tag_label(mode->tags[i]);
        if (!label) {
            snprintf(fallback, sizeof(fallback), "0x%04X", mode->tags[i]);
            label = fallback;
        }
        if (i > 0) {
            append_text(buf, len, ", ");
        }
        append_text(buf, len, label);
    }
}

static void add_rvc_clean_mode_dropdown(lv_obj_t *row, const matter_device_list_node_t *node,
                                        const rvc_clean_mode_t *clean_modes, size_t count)
{
    rvc_clean_mode_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return;
    }
    ctx->node_id = node->node_id;
    ctx->endpoint_id = node->endpoint_id;

    char options[RVC_MAX_CLEAN_MODES * 96] = {0};
    size_t selected = fill_clean_mode_options(ctx, node, clean_modes, count, options, sizeof(options));

    lv_obj_t *selector = lv_obj_create(row);
    lv_obj_remove_style_all(selector);
    lv_obj_set_height(selector, 112);
    lv_obj_set_flex_grow(selector, 1);
    lv_obj_set_flex_flow(selector, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(selector, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(selector, 8, 0);
    lv_obj_remove_flag(selector, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(selector, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *dropdown = lv_dropdown_create(selector);
    s_clean_dropdown = dropdown;
    s_clean_ctx = ctx;
    lv_dropdown_set_options(dropdown, options);
    lv_dropdown_set_selected(dropdown, selected);
    lv_obj_set_size(dropdown, LV_PCT(100), 68);
    lv_obj_set_style_radius(dropdown, 12, 0);
    lv_obj_set_style_bg_color(dropdown, lv_color_hex(0x303A52), 0);
    lv_obj_set_style_bg_opa(dropdown, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(dropdown, 1, 0);
    lv_obj_set_style_border_color(dropdown, lv_color_hex(0x4B5875), 0);
    lv_obj_set_style_text_color(dropdown, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(dropdown, &lv_font_montserrat_24, 0);
    lv_obj_set_style_pad_hor(dropdown, 18, 0);
    lv_obj_set_style_pad_ver(dropdown, 12, 0);
    lv_obj_t *list = lv_dropdown_get_list(dropdown);
    if (list) {
        lv_obj_set_style_bg_color(list, UI_COLOR_SURFACE_HI, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(list, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(list, lv_color_hex(0x4B5875), LV_PART_MAIN);
        lv_obj_set_style_radius(list, 12, LV_PART_MAIN);
        lv_obj_set_style_text_color(list, UI_COLOR_TEXT, LV_PART_MAIN);
        lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN);
        lv_obj_set_style_bg_color(list, UI_COLOR_ACCENT_DIM, LV_PART_SELECTED);
        lv_obj_set_style_text_color(list, UI_COLOR_TEXT, LV_PART_SELECTED);
    }
    lv_obj_add_flag(dropdown, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    lv_obj_add_flag(dropdown, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(dropdown, on_rvc_clean_mode_changed, LV_EVENT_VALUE_CHANGED, ctx);
    if (!node->is_online) {
        lv_obj_add_state(dropdown, LV_STATE_DISABLED);
        lv_obj_set_style_opa(dropdown, LV_OPA_50, 0);
    }
    lv_obj_add_event_cb(dropdown, rvc_clean_mode_ctx_free, LV_EVENT_DELETE, ctx);

    lv_obj_t *tag_label = lv_label_create(selector);
    ctx->tag_label = tag_label;
    lv_label_set_text(tag_label, ctx->tag_texts[selected]);
    lv_obj_set_width(tag_label, LV_PCT(100));
    lv_label_set_long_mode(tag_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(tag_label, UI_COLOR_TEXT_DIM, 0);
    lv_obj_set_style_text_font(tag_label, &lv_font_montserrat_20, 0);
}

void ui_detail_add_rvc_actions(lv_obj_t *row, const matter_device_list_node_t *node)
{
    const matter_ctrl_rvc_action_t primary = rvc_primary_action(node);
    s_primary_btn = add_rvc_button(row, rvc_primary_label(primary), node, primary, &s_primary_ctx);
    s_primary_label = s_primary_btn ? lv_obj_get_child(s_primary_btn, 0) : NULL;
    s_home_btn = add_rvc_button(row, "Go Home", node, MATTER_CTRL_RVC_GO_HOME, &s_home_ctx);
}

void ui_detail_add_rvc_clean_mode_controls(lv_obj_t *scr, const matter_device_list_node_t *node)
{
    rvc_clean_mode_t clean_modes[RVC_MAX_CLEAN_MODES] = {0};
    size_t count = node ? matter_rvc_copy_clean_modes(node->node_id, node->endpoint_id, clean_modes,
                                                      RVC_MAX_CLEAN_MODES) : 0;
    if (count == 0) {
        return;
    }

    lv_obj_t *row = ui_make_row(scr, 144);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 540);
    ui_add_row_label(row, "Clean mode");
    if (count > RVC_MAX_CLEAN_MODES) {
        count = RVC_MAX_CLEAN_MODES;
    }
    add_rvc_clean_mode_dropdown(row, node, clean_modes, count);
}

static void update_rvc_button(lv_obj_t *btn, rvc_action_ctx_t *ctx, const matter_device_list_node_t *node,
                              matter_ctrl_rvc_action_t action)
{
    if (!btn || !ctx || !lv_obj_is_valid(btn)) {
        return;
    }
    ctx->action = action;
    if (rvc_action_enabled(node, action)) {
        lv_obj_remove_state(btn, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(btn, LV_STATE_DISABLED);
    }
}

void ui_detail_update_rvc_controls(const matter_device_list_node_t *node)
{
    if (!node || node->device_type != MATTER_DEVICE_RVC) {
        return;
    }

    const matter_ctrl_rvc_action_t primary = rvc_primary_action(node);
    update_rvc_button(s_primary_btn, s_primary_ctx, node, primary);
    if (s_primary_label && lv_obj_is_valid(s_primary_label)) {
        lv_label_set_text(s_primary_label, rvc_primary_label(primary));
    }
    update_rvc_button(s_home_btn, s_home_ctx, node, MATTER_CTRL_RVC_GO_HOME);

    rvc_clean_mode_t clean_modes[RVC_MAX_CLEAN_MODES] = {0};
    size_t count = matter_rvc_copy_clean_modes(node->node_id, node->endpoint_id, clean_modes, RVC_MAX_CLEAN_MODES);
    if (count > RVC_MAX_CLEAN_MODES) {
        count = RVC_MAX_CLEAN_MODES;
    }
    if (count == 0) {
        return;
    }
    if (!s_clean_dropdown || !s_clean_ctx || !lv_obj_is_valid(s_clean_dropdown)) {
        ui_show_detail_locked(node->node_id, node->endpoint_id);
        return;
    }
    if (lv_obj_has_state(s_clean_dropdown, LV_STATE_PRESSED)) {
        return;
    }

    char options[RVC_MAX_CLEAN_MODES * 96] = {0};
    size_t selected = fill_clean_mode_options(s_clean_ctx, node, clean_modes, count, options, sizeof(options));
    lv_dropdown_set_options(s_clean_dropdown, options);
    lv_dropdown_set_selected(s_clean_dropdown, selected);
    if (node->is_online) {
        lv_obj_remove_state(s_clean_dropdown, LV_STATE_DISABLED);
        lv_obj_set_style_opa(s_clean_dropdown, LV_OPA_COVER, 0);
    } else {
        lv_obj_add_state(s_clean_dropdown, LV_STATE_DISABLED);
        lv_obj_set_style_opa(s_clean_dropdown, LV_OPA_50, 0);
    }
    if (s_clean_ctx->tag_label && lv_obj_is_valid(s_clean_ctx->tag_label)) {
        lv_label_set_text(s_clean_ctx->tag_label, s_clean_ctx->tag_texts[selected]);
    }
}
