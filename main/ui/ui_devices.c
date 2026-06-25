#include "ui_internal.h"

#include "devices/onoff.h"
#include "viewmodel/devices_view_model.h"
#include "icons.h"
#include "theme.h"
#include "tile_size.h"
#include "ui_main.h"

#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SENSOR_TILE_ROTATE_MS 1400
#define RENDER_RETRY_MS       120
#define UI_MAX_TILES_PER_PAGE 6

#define RVC_OP_RUNNING      0x01
#define RVC_OP_CLEANING_MOP 0x44

static lv_obj_t *s_screen;
static lv_obj_t *s_grid;
static lv_obj_t *s_placeholder;
static lv_obj_t *s_prev;
static lv_obj_t *s_next;
static lv_obj_t *s_page_label;
static lv_timer_t *s_sensor_rotate_timer;
static lv_timer_t *s_render_retry_timer;
static tile_geom_t s_geom;
static size_t s_page;
static devices_vm_snapshot_t s_snapshot;
static matter_device_list_node_t *s_page_devices;

typedef struct {
    lv_obj_t *tile;
    lv_obj_t *icon;
    lv_obj_t *type;
    lv_obj_t *name;
    lv_obj_t *state;
    ui_tile_ctx_t ctx;
} ui_device_tile_t;

static ui_device_tile_t s_tiles[UI_MAX_TILES_PER_PAGE];

static void open_detail_from_ctx(const ui_tile_ctx_t *ctx);
static void on_tile_clicked(lv_event_t *e);
static void on_tile_long_pressed(lv_event_t *e);
static void render_retry_cb(lv_timer_t *timer);

static bool ensure_page_devices(void)
{
    if (s_page_devices) {
        return true;
    }
    s_page_devices = (matter_device_list_node_t *)heap_caps_calloc(UI_MAX_TILES_PER_PAGE, sizeof(s_page_devices[0]),
                                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_page_devices != NULL;
}

static void schedule_render_retry(void)
{
    if (!s_render_retry_timer) {
        s_render_retry_timer = lv_timer_create(render_retry_cb, RENDER_RETRY_MS, NULL);
        return;
    }
    lv_timer_set_period(s_render_retry_timer, RENDER_RETRY_MS);
    lv_timer_reset(s_render_retry_timer);
    lv_timer_resume(s_render_retry_timer);
}

static void render_retry_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_render_retry_timer) {
        lv_timer_pause(s_render_retry_timer);
    }
    ui_render_devices();
}

static void sensor_rotate_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!devices_vm_get_status(&s_snapshot) || !devices_vm_state_reload_enabled(s_snapshot.state)) {
        return;
    }
    ui_render_devices();
}

static void set_sensor_rotate_timer(bool enabled)
{
    if (enabled && !s_sensor_rotate_timer) {
        s_sensor_rotate_timer = lv_timer_create(sensor_rotate_cb, SENSOR_TILE_ROTATE_MS, NULL);
    } else if (enabled && s_sensor_rotate_timer) {
        lv_timer_resume(s_sensor_rotate_timer);
    } else if (!enabled && s_sensor_rotate_timer) {
        lv_timer_pause(s_sensor_rotate_timer);
    }
}

void ui_devices_reset(void)
{
    if (s_screen && lv_obj_is_valid(s_screen)) {
        lv_obj_delete(s_screen);
    }
    ui_devices_forget();
}

void ui_devices_forget(void)
{
    s_screen = NULL;
    s_grid = NULL;
    s_placeholder = NULL;
    s_prev = NULL;
    s_next = NULL;
    s_page_label = NULL;
    memset(s_tiles, 0, sizeof(s_tiles));
    if (s_render_retry_timer) {
        lv_timer_pause(s_render_retry_timer);
    }
    set_sensor_rotate_timer(false);
    s_page = 0;
}

static void on_deleted(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == s_screen) {
        ui_devices_forget();
    }
}

static size_t total_pages_for(size_t device_num)
{
    const size_t tiles_per_page = s_geom.tiles_per_page > 0 ? (size_t)s_geom.tiles_per_page : 1;
    return device_num == 0 ? 1 : (device_num + tiles_per_page - 1) / tiles_per_page;
}

static void update_nav(size_t device_num)
{
    const size_t pages = total_pages_for(device_num);
    const bool show = pages > 1;
    if (s_page >= pages) {
        s_page = pages - 1;
    }
    if (s_prev) {
        (show && s_page > 0 ? lv_obj_remove_flag : lv_obj_add_flag)(s_prev, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_next) {
        (show && s_page + 1 < pages ? lv_obj_remove_flag : lv_obj_add_flag)(s_next, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_page_label) {
        (show ? lv_obj_remove_flag : lv_obj_add_flag)(s_page_label, LV_OBJ_FLAG_HIDDEN);
        char text[24];
        snprintf(text, sizeof(text), "%u / %u", (unsigned)(s_page + 1), (unsigned)pages);
        lv_label_set_text(s_page_label, text);
    }
}

static void fill_tile_ctx(ui_tile_ctx_t *ctx, const matter_device_list_node_t *node, int64_t now_ms)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->node_id = node->node_id;
    ctx->endpoint_id = node->endpoint_id;
    ctx->device_type = node->device_type;
    ctx->online = node->is_online;
    ctx->accent = ui_type_accent(node->device_type);
    strlcpy(ctx->icon, ui_type_icon(node->device_type), sizeof(ctx->icon));
    if (node->device_type == MATTER_DEVICE_LIGHT) {
        ctx->onoff = node->state.light.onoff;
        strlcpy(ctx->icon, node->state.light.onoff ? ICON_DEV_LIGHT : ICON_DEV_LIGHT_OFF, sizeof(ctx->icon));
    } else if (node->device_type == MATTER_DEVICE_SWITCH) {
        ctx->onoff = node->state.switch_device.onoff;
    } else if (node->device_type == MATTER_DEVICE_DOOR_LOCK) {
        ctx->onoff = node->state.door_lock.lock_state == 1;
        strlcpy(ctx->icon, node->state.door_lock.lock_state == 2 ? ICON_DEV_LOCK_OPEN : ICON_DEV_LOCK,
                sizeof(ctx->icon));
    } else if (node->device_type == MATTER_DEVICE_RVC) {
        const bool running = node->state.rvc.operational_state == RVC_OP_RUNNING ||
                             node->state.rvc.operational_state == RVC_OP_CLEANING_MOP;
        strlcpy(ctx->icon, running ? ICON_DEV_RVC_ON : ICON_DEV_RVC, sizeof(ctx->icon));
    }
    strlcpy(ctx->name, node->name, sizeof(ctx->name));

    if (!node->is_online) {
        snprintf(ctx->state, sizeof(ctx->state), "OFFLINE");
        return;
    }
    ui_format_node_state(node, ctx->state, sizeof(ctx->state));
    if (node->device_type == MATTER_DEVICE_SENSOR) {
        ctx->flash = ui_sensor_flash_active(&node->state.sensor, now_ms);
        if (ctx->flash && node->state.sensor.focus_kind < MATTER_SENSOR_KIND_COUNT) {
            ctx->accent = ui_sensor_kind_accent(node->state.sensor.focus_kind);
        }
    } else if (node->device_type == MATTER_DEVICE_RVC) {
        ctx->flash = ui_rvc_flash_active(&node->state.rvc, now_ms);
    }
}

static lv_obj_t *make_tile_label(lv_obj_t *tile, const lv_font_t *font, lv_align_t align, int32_t x, int32_t y,
                                 int32_t width)
{
    lv_obj_t *label = lv_label_create(tile);
    lv_obj_set_style_text_font(label, font, 0);
    if (width > 0) {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    }
    lv_obj_align(label, align, x, y);
    return label;
}

static void update_tile_view(ui_device_tile_t *view, const ui_tile_ctx_t *ctx)
{
    if (!view || !view->tile || !lv_obj_is_valid(view->tile)) {
        return;
    }

    view->ctx = *ctx;
    const bool toggled_on = ctx->online && ctx->onoff &&
                            (ctx->device_type == MATTER_DEVICE_LIGHT || ctx->device_type == MATTER_DEVICE_SWITCH ||
                             ctx->device_type == MATTER_DEVICE_DOOR_LOCK);
    const bool active_tile = toggled_on || ctx->flash;

    if (active_tile) {
        ui_theme_style_color_tile_static(view->tile, ctx->accent);
    } else {
        ui_theme_style_muted_tile_static(view->tile, ctx->accent);
    }
    lv_obj_set_style_opa(view->tile, ctx->online ? LV_OPA_COVER : LV_OPA_50, 0);
    if (ctx->online) {
        lv_obj_add_flag(view->tile, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_remove_flag(view->tile, LV_OBJ_FLAG_CLICKABLE);
    }

    const lv_color_t main = active_tile ? lv_color_white() : UI_COLOR_TEXT;
    const lv_color_t muted = active_tile ? lv_color_white() : UI_COLOR_TEXT_DIM;
    const char *icon = ctx->icon[0] ? ctx->icon : ui_type_icon(ctx->device_type);
    lv_label_set_text(view->icon, icon);
    lv_obj_set_style_text_color(view->icon, active_tile ? lv_color_white() : ctx->accent, 0);
    (icon && icon[0] ? lv_obj_remove_flag : lv_obj_add_flag)(view->icon, LV_OBJ_FLAG_HIDDEN);

    lv_label_set_text(view->type, ui_type_name(ctx->device_type));
    lv_obj_set_style_text_color(view->type, muted, 0);
    lv_label_set_text(view->name, ctx->name[0] ? ctx->name : ui_type_name(ctx->device_type));
    lv_obj_set_style_text_color(view->name, main, 0);
    lv_label_set_text(view->state, ctx->state[0] ? ctx->state : (ctx->online ? "ONLINE" : "OFFLINE"));
    lv_obj_set_style_text_color(view->state, muted, 0);
    lv_obj_remove_flag(view->tile, LV_OBJ_FLAG_HIDDEN);
}

static ui_device_tile_t *tile_view_for_obj(lv_obj_t *tile)
{
    for (size_t i = 0; i < UI_MAX_TILES_PER_PAGE; ++i) {
        if (s_tiles[i].tile == tile) {
            return &s_tiles[i];
        }
    }
    return NULL;
}

static void create_tile_view(ui_device_tile_t *view)
{
    if (!view || (view->tile && lv_obj_is_valid(view->tile))) {
        return;
    }
    memset(view, 0, sizeof(*view));
    view->tile = lv_obj_create(s_grid);
    lv_obj_set_size(view->tile, s_geom.tile_w, s_geom.tile_h);
    lv_obj_remove_flag(view->tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(view->tile, on_tile_clicked, LV_EVENT_SHORT_CLICKED, &view->ctx);
    lv_obj_add_event_cb(view->tile, on_tile_long_pressed, LV_EVENT_LONG_PRESSED, &view->ctx);
    view->icon = make_tile_label(view->tile, s_geom.icon_font, LV_ALIGN_TOP_RIGHT, 0, 0, 0);
    view->type = make_tile_label(view->tile, &lv_font_montserrat_16, LV_ALIGN_TOP_LEFT, 0, 0, s_geom.tile_w - 96);
    view->name = make_tile_label(view->tile, s_geom.name_font, LV_ALIGN_BOTTOM_LEFT, 0, -28, s_geom.tile_w - 32);
    view->state = make_tile_label(view->tile, &lv_font_montserrat_20, LV_ALIGN_BOTTOM_LEFT, 0, 0, s_geom.tile_w - 32);
}

static void on_tile_clicked(lv_event_t *e)
{
    ui_tile_ctx_t *ctx = (ui_tile_ctx_t *)lv_event_get_user_data(e);
    if (!ctx) {
        return;
    }
    if (!ctx->online) {
        return;
    }
    if (ctx->device_type != MATTER_DEVICE_LIGHT && ctx->device_type != MATTER_DEVICE_SWITCH) {
        open_detail_from_ctx(ctx);
        return;
    }

    const bool desired_on = !ctx->onoff;
    ctx->onoff = desired_on;
    snprintf(ctx->state, sizeof(ctx->state), "%s", ctx->onoff ? "ON" : "OFF");
    update_tile_view(tile_view_for_obj(lv_event_get_current_target_obj(e)), ctx);
    ESP_ERROR_CHECK_WITHOUT_ABORT(matter_onoff_set(ctx->node_id, ctx->endpoint_id, desired_on));
}

static void open_detail_async(void *arg)
{
    ui_tile_ctx_t *ctx = (ui_tile_ctx_t *)arg;
    if (ctx) {
        ui_show_detail_locked(ctx->node_id, ctx->endpoint_id);
        free(ctx);
    }
}

static void open_detail_from_ctx(const ui_tile_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    ui_tile_ctx_t *copy = malloc(sizeof(*copy));
    if (!copy) {
        return;
    }
    *copy = *ctx;
    lv_async_call(open_detail_async, copy);
}

static void on_tile_long_pressed(lv_event_t *e)
{
    ui_tile_ctx_t *ctx = (ui_tile_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->online) {
        return;
    }
    open_detail_from_ctx(ctx);
}

static void format_empty_state(char *buf, size_t len)
{
    switch (s_snapshot.state) {
    case DEVICES_VM_STATE_NOT_PROVISIONED:
        snprintf(buf, len, "Controller not set up\nScan the QR code with ESP RainMaker first.");
        break;
    case DEVICES_VM_STATE_FETCHING:
        snprintf(buf, len, "Loading Matter devices\nFetching the RainMaker Matter node list...");
        break;
    case DEVICES_VM_STATE_DISCOVERING:
        snprintf(buf, len, "Loading Matter devices\nReading local Matter descriptors and endpoints...");
        break;
    case DEVICES_VM_STATE_SUBSCRIBING:
        snprintf(buf, len, "Loading Matter devices\nSubscribing to live device state...");
        break;
    case DEVICES_VM_STATE_IDLE:
    case DEVICES_VM_STATE_RELOAD_FAILED:
    default:
        snprintf(buf, len,
                 "No Matter devices to show\n"
                 "Network error, or no Matter devices were added in ESP RainMaker.\n"
                 "Supported: lights, switches, sensors, locks, robot vacuums.\n"
                 "Add devices, then use Settings > Reload.");
        break;
    }
}

void ui_render_devices(void)
{
    if (!s_grid || !lv_obj_is_valid(s_grid)) {
        return;
    }

    size_t device_num = 0;
    size_t page_count = 0;
    bool needs_periodic_render = false;

    if (!devices_vm_get_snapshot(&s_snapshot)) {
        schedule_render_retry();
        return;
    }
    device_num = s_snapshot.device_count;
    const size_t pages = total_pages_for(device_num);
    if (s_page >= pages) {
        s_page = pages - 1;
    }
    if (device_num > 0) {
        const size_t tiles_per_page = s_geom.tiles_per_page > 0 ? (size_t)s_geom.tiles_per_page : 1;
        const size_t start = s_page * tiles_per_page;
        const int64_t now_ms = esp_timer_get_time() / 1000;
        size_t copied_count = 0;
        if (!ensure_page_devices() || !devices_vm_copy_devices(start, UI_MAX_TILES_PER_PAGE, s_page_devices,
                                                                   &copied_count)) {
            schedule_render_retry();
            return;
        }
        for (size_t index = 0; index < copied_count; ++index) {
            const matter_device_list_node_t *node = &s_page_devices[index];
            if (node->device_type == MATTER_DEVICE_SENSOR) {
                needs_periodic_render = true;
            } else if (node->device_type == MATTER_DEVICE_RVC &&
                       ui_rvc_flash_active(&node->state.rvc, now_ms)) {
                needs_periodic_render = true;
            }
            ++page_count;
        }
        ui_tile_ctx_t page_nodes[UI_MAX_TILES_PER_PAGE];
        for (size_t index = 0; index < page_count; ++index) {
            fill_tile_ctx(&page_nodes[index], &s_page_devices[index], now_ms);
        }
        for (size_t i = 0; i < page_count; ++i) {
            create_tile_view(&s_tiles[i]);
            update_tile_view(&s_tiles[i], &page_nodes[i]);
        }
        for (size_t i = page_count; i < UI_MAX_TILES_PER_PAGE; ++i) {
            if (s_tiles[i].tile && lv_obj_is_valid(s_tiles[i].tile)) {
                lv_obj_add_flag(s_tiles[i].tile, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    if (device_num == 0) {
        set_sensor_rotate_timer(false);
        for (size_t i = 0; i < UI_MAX_TILES_PER_PAGE; ++i) {
            if (s_tiles[i].tile && lv_obj_is_valid(s_tiles[i].tile)) {
                lv_obj_add_flag(s_tiles[i].tile, LV_OBJ_FLAG_HIDDEN);
            }
        }
        char text[256];
        format_empty_state(text, sizeof(text));
        if (!s_placeholder || !lv_obj_is_valid(s_placeholder)) {
            s_placeholder = lv_label_create(s_screen);
            lv_obj_set_style_text_color(s_placeholder, UI_COLOR_TEXT_DIM, 0);
            lv_obj_set_style_text_font(s_placeholder, &lv_font_montserrat_20, 0);
            lv_obj_set_width(s_placeholder, 680);
            lv_label_set_long_mode(s_placeholder, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_align(s_placeholder, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(s_placeholder, LV_ALIGN_CENTER, 0, 36);
        }
        lv_label_set_text(s_placeholder, text);
        lv_obj_remove_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
        update_nav(device_num);
        return;
    }
    if (s_placeholder && lv_obj_is_valid(s_placeholder)) {
        lv_obj_add_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
    }

    update_nav(device_num);
    set_sensor_rotate_timer(needs_periodic_render);
}

static void on_prev(lv_event_t *e)
{
    (void)e;
    if (s_page > 0) {
        --s_page;
        ui_render_devices();
    }
}

static void on_next(lv_event_t *e)
{
    (void)e;
    if (!devices_vm_get_status(&s_snapshot)) {
        return;
    }
    const bool has_next = s_page + 1 < total_pages_for(s_snapshot.device_count);
    if (has_next) {
        ++s_page;
        ui_render_devices();
    }
}

static void build_devices(void)
{
    tile_size_geom(tile_size_get(), &s_geom);

    s_screen = lv_obj_create(NULL);
    lv_obj_add_event_cb(s_screen, on_deleted, LV_EVENT_DELETE, NULL);
    ui_theme_apply_root(s_screen);
    ui_theme_add_accent_strip(s_screen, DEVICES_ACCENT);
    ui_make_status_bar(s_screen, "Devices  >  All");

    ui_add_text(s_screen, "Devices", &lv_font_montserrat_48, UI_COLOR_TEXT, LV_ALIGN_TOP_LEFT, 0, 88, 0);

    s_prev = ui_make_nav_btn(s_screen, "<", on_prev);
    lv_obj_align(s_prev, LV_ALIGN_TOP_MID, -120, 90);

    s_page_label = lv_label_create(s_screen);
    lv_label_set_text(s_page_label, "");
    lv_obj_set_style_text_color(s_page_label, UI_COLOR_TEXT, 0);
    lv_obj_set_style_text_font(s_page_label, &lv_font_montserrat_24, 0);
    lv_obj_set_width(s_page_label, 120);
    lv_obj_set_style_text_align(s_page_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_page_label, LV_ALIGN_TOP_MID, 0, 104);

    s_next = ui_make_nav_btn(s_screen, ">", on_next);
    lv_obj_align(s_next, LV_ALIGN_TOP_MID, 120, 90);

    s_grid = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_grid);
    const int32_t grid_h = s_geom.rows * s_geom.tile_h + (s_geom.rows - 1) * s_geom.row_gap;
    lv_obj_set_size(s_grid, LV_PCT(100), grid_h);
    lv_obj_align(s_grid, LV_ALIGN_TOP_MID, 0, 170);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(s_grid, s_geom.col_gap, 0);
    lv_obj_set_style_pad_row(s_grid, s_geom.row_gap, 0);
    lv_obj_remove_flag(s_grid, LV_OBJ_FLAG_SCROLLABLE);
}

void ui_show_devices_locked(void)
{
    ui_screen_id = UI_SCREEN_DEVICES;
    if (!s_screen || !lv_obj_is_valid(s_screen)) {
        build_devices();
    }
    ui_render_devices();
    ui_load_screen(s_screen);
}
