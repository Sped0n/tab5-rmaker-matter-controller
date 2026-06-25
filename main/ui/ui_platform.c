#include "ui_platform.h"

#include <inttypes.h>
#include <string.h>

#include <dev_display_lcd.h>
#include <dev_lcd_touch.h>
#include <dev_ledc_ctrl.h>
#include <driver/ledc.h>
#include <esp_board_manager.h>
#include <esp_board_manager_defs.h>
#include <esp_board_periph.h>
#include <esp_check.h>
#include <esp_log.h>
#include <esp_lv_adapter.h>
#include <nvs.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <lvgl.h>

static const char *TAG = "ui_platform";
static const char *NVS_NAMESPACE = "ui";
static const char *NVS_BRIGHTNESS_KEY = "brightness";
static const char *NVS_DISPLAY_FLIPPED_KEY = "display_flip";
static bool s_initialized;
static bool s_started;
static lv_display_t *s_display;
static lv_indev_t *s_touch;
static int s_brightness = 100;
static bool s_display_flipped;

typedef struct {
    uint16_t phy_w;
    uint16_t phy_h;
    esp_lv_adapter_rotation_t rotation;
} touch_transform_t;

static touch_transform_t s_touch_transform;

static int clamp_brightness(int percent)
{
    if (percent < UI_PLATFORM_BRIGHTNESS_MIN) {
        return UI_PLATFORM_BRIGHTNESS_MIN;
    }
    if (percent > UI_PLATFORM_BRIGHTNESS_MAX) {
        return UI_PLATFORM_BRIGHTNESS_MAX;
    }
    return percent;
}

static esp_err_t load_u8(const char *key, uint8_t *out)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_get_u8(handle, key, out);
    nvs_close(handle);
    return err;
}

static esp_err_t save_u8(const char *key, uint8_t value)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(handle, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static esp_err_t apply_brightness(int percent)
{
    periph_ledc_handle_t *ledc_handle = NULL;
    dev_ledc_ctrl_config_t *dev_ledc_cfg = NULL;
    periph_ledc_config_t *ledc_config = NULL;

    ESP_RETURN_ON_ERROR(esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS,
                                                            (void **)&ledc_handle), TAG,
                        "Failed to get LCD brightness handle");
    ESP_RETURN_ON_ERROR(esp_board_manager_get_device_config(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS,
                                                            (void **)&dev_ledc_cfg), TAG,
                        "Failed to get LCD brightness config");
    ESP_RETURN_ON_FALSE(dev_ledc_cfg && dev_ledc_cfg->ledc_name, ESP_ERR_INVALID_STATE, TAG,
                        "LCD brightness LEDC config is missing");
    ESP_RETURN_ON_ERROR(esp_board_periph_get_config(dev_ledc_cfg->ledc_name, (void **)&ledc_config), TAG,
                        "Failed to get LCD brightness LEDC peripheral config");

    const uint32_t max_duty = (1U << (uint32_t)ledc_config->duty_resolution) - 1;
    const uint32_t duty = (percent * max_duty) / 100;
    ESP_RETURN_ON_ERROR(ledc_set_duty(ledc_handle->speed_mode, ledc_handle->channel, duty), TAG,
                        "Failed to set LCD brightness duty");
    ESP_RETURN_ON_ERROR(ledc_update_duty(ledc_handle->speed_mode, ledc_handle->channel), TAG,
                        "Failed to update LCD brightness duty");
    return ESP_OK;
}

static void load_display_settings(void)
{
    uint8_t value = 0;
    if (load_u8(NVS_BRIGHTNESS_KEY, &value) == ESP_OK) {
        s_brightness = clamp_brightness(value);
    }
    if (load_u8(NVS_DISPLAY_FLIPPED_KEY, &value) == ESP_OK) {
        s_display_flipped = value != 0;
    }
}

static esp_err_t init_board_devices(void)
{
    ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_GPIO_EXPANDER), TAG,
                        "Failed to init board device %s", ESP_BOARD_DEVICE_NAME_GPIO_EXPANDER);

    esp_err_t ret = esp_board_device_power_ctrl(ESP_BOARD_DEVICE_NAME_LCD_TOUCH, true);
    if (ret == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(500));
    } else {
        ESP_LOGW(TAG, "Failed to pre-power lcd_touch: %s, continuing", esp_err_to_name(ret));
    }

    ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_LCD_TOUCH), TAG,
                        "Failed to init board device %s", ESP_BOARD_DEVICE_NAME_LCD_TOUCH);

    ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD), TAG,
                        "Failed to init board device %s", ESP_BOARD_DEVICE_NAME_DISPLAY_LCD);

    ret = esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Failed to init lcd_brightness: %s, continuing", esp_err_to_name(ret));
    }

    return ESP_OK;
}

#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_DSI_SUPPORT
static esp_lv_adapter_rotation_t get_rotation(const dev_display_lcd_config_t *lcd_cfg)
{
    (void)lcd_cfg;
    return s_display_flipped ? ESP_LV_ADAPTER_ROTATE_270 : ESP_LV_ADAPTER_ROTATE_90;
}

static esp_lv_adapter_tear_avoid_mode_t get_tear_mode(uint8_t num_fbs)
{
    if (num_fbs >= 3) {
        return ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL;
    }
    if (num_fbs == 2) {
        return ESP_LV_ADAPTER_TEAR_AVOID_MODE_DOUBLE_PARTIAL;
    }
    return ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE;
}
#endif

static esp_err_t read_rotated_touch(esp_lcd_touch_handle_t tp, esp_lcd_touch_point_data_t *points, uint8_t *count,
                                    uint8_t max_count, void *user_ctx)
{
    const touch_transform_t *transform = (const touch_transform_t *)user_ctx;
    esp_lcd_touch_read_data(tp);
    esp_err_t ret = esp_lcd_touch_get_data(tp, points, count, max_count);
    if (ret != ESP_OK || !transform || !count) {
        return ret;
    }

    for (uint8_t i = 0; i < *count; ++i) {
        const uint16_t raw_x = points[i].x;
        const uint16_t raw_y = points[i].y;
        switch (transform->rotation) {
        case ESP_LV_ADAPTER_ROTATE_90:
            points[i].x = raw_y;
            points[i].y = transform->phy_w > raw_x ? transform->phy_w - 1 - raw_x : 0;
            break;
        case ESP_LV_ADAPTER_ROTATE_270:
            points[i].x = transform->phy_h > raw_y ? transform->phy_h - 1 - raw_y : 0;
            points[i].y = raw_x;
            break;
        case ESP_LV_ADAPTER_ROTATE_180:
            points[i].x = transform->phy_w > raw_x ? transform->phy_w - 1 - raw_x : 0;
            points[i].y = transform->phy_h > raw_y ? transform->phy_h - 1 - raw_y : 0;
            break;
        default:
            break;
        }
    }
    return ESP_OK;
}

static esp_err_t register_touch_input(const dev_display_lcd_config_t *lcd_cfg, esp_lv_adapter_rotation_t rotation)
{
#if CONFIG_ESP_BOARD_DEV_LCD_TOUCH_SUPPORT
    void *touch_handle = NULL;
    if (esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_LCD_TOUCH, &touch_handle) == ESP_OK && touch_handle) {
        dev_lcd_touch_handles_t *touch_handles = (dev_lcd_touch_handles_t *)touch_handle;
        s_touch_transform = (touch_transform_t) {
            .phy_w = lcd_cfg->lcd_width,
            .phy_h = lcd_cfg->lcd_height,
            .rotation = rotation,
        };
        esp_lv_adapter_touch_config_t touch_cfg = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(s_display,
                                                                                       touch_handles->touch_handle);
        touch_cfg.callbacks.custom_touch_read = read_rotated_touch;
        touch_cfg.callbacks.user_ctx = &s_touch_transform;
        s_touch = esp_lv_adapter_register_touch(&touch_cfg);
        if (!s_touch) {
            ESP_LOGW(TAG, "Failed to add touch input");
        }
    }
#else
    (void)lcd_cfg;
    (void)rotation;
#endif
    return ESP_OK;
}

static esp_err_t register_display_and_touch(void)
{
    void *lcd_handle = NULL;
    dev_display_lcd_config_t *lcd_cfg = NULL;
    ESP_RETURN_ON_ERROR(esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD, &lcd_handle), TAG,
                        "Failed to get LCD handle");
    ESP_RETURN_ON_ERROR(esp_board_manager_get_device_config(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD, (void **)&lcd_cfg), TAG,
                        "Failed to get LCD config");

    dev_display_lcd_handles_t *lcd_handles = (dev_display_lcd_handles_t *)lcd_handle;
    if (strcmp(lcd_cfg->sub_type, ESP_BOARD_DEVICE_LCD_SUB_TYPE_DSI) != 0) {
        ESP_LOGE(TAG, "Unsupported LCD subtype for Tab5: %s", lcd_cfg->sub_type);
        return ESP_ERR_NOT_SUPPORTED;
    }

#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_DSI_SUPPORT
    esp_lv_adapter_rotation_t rotation = get_rotation(lcd_cfg);
    esp_lv_adapter_display_config_t display_cfg = ESP_LV_ADAPTER_DISPLAY_MIPI_DEFAULT_CONFIG(
        lcd_handles->panel_handle,
        lcd_handles->io_handle,
        lcd_cfg->lcd_width,
        lcd_cfg->lcd_height,
        rotation);
    display_cfg.profile.use_psram = true;
    display_cfg.tear_avoid_mode = rotation == ESP_LV_ADAPTER_ROTATE_90 || rotation == ESP_LV_ADAPTER_ROTATE_270
                                      ? ESP_LV_ADAPTER_TEAR_AVOID_MODE_DOUBLE_PARTIAL
                                      : get_tear_mode(lcd_cfg->sub_cfg.dsi.dpi_config.num_fbs);
    ESP_LOGI(TAG, "Register display: subtype=%s, size=%dx%d, rotation=%d, fbs=%d, tear_mode=%d",
             lcd_cfg->sub_type, lcd_cfg->lcd_width, lcd_cfg->lcd_height, rotation,
             lcd_cfg->sub_cfg.dsi.dpi_config.num_fbs, display_cfg.tear_avoid_mode);
    s_display = esp_lv_adapter_register_display(&display_cfg);
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
    ESP_RETURN_ON_FALSE(s_display != NULL, ESP_FAIL, TAG, "Failed to add display");
    ESP_LOGI(TAG, "LVGL display registered: hor=%" PRIi32 ", ver=%" PRIi32,
             lv_display_get_horizontal_resolution(s_display), lv_display_get_vertical_resolution(s_display));

    return register_touch_input(lcd_cfg, rotation);
}

esp_err_t ui_platform_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(init_board_devices(), TAG, "Failed to init required board devices");
    load_display_settings();
    ESP_ERROR_CHECK_WITHOUT_ABORT(apply_brightness(s_brightness));

    esp_lv_adapter_config_t adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    adapter_cfg.task_priority = 5;
    adapter_cfg.task_stack_size = 8192;
    adapter_cfg.task_core_id = -1;
    adapter_cfg.tick_period_ms = 2;
    adapter_cfg.task_max_delay_ms = 16;
    ESP_RETURN_ON_ERROR(esp_lv_adapter_init(&adapter_cfg), TAG, "Failed to init LVGL adapter");
    ESP_RETURN_ON_ERROR(register_display_and_touch(), TAG, "Failed to register display and touch");

    s_initialized = true;
    return ESP_OK;
}

esp_err_t ui_platform_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(esp_lv_adapter_start(), TAG, "Failed to start LVGL adapter");
    s_started = true;
    return ESP_OK;
}

void ui_refresh_now(void)
{
    esp_err_t ret = esp_lv_adapter_refresh_now(s_display);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "LVGL refresh_now failed: %s", esp_err_to_name(ret));
    }
}

void ui_acquire(void)
{
    (void)esp_lv_adapter_lock(-1);
}

bool ui_try_acquire(uint32_t timeout_ms)
{
    return esp_lv_adapter_lock((int)timeout_ms) == ESP_OK;
}

void ui_release(void)
{
    esp_lv_adapter_unlock();
}

int ui_platform_brightness_get(void)
{
    return s_brightness;
}

esp_err_t ui_platform_brightness_set(int percent)
{
    percent = clamp_brightness(percent);
    ESP_RETURN_ON_ERROR(apply_brightness(percent), TAG, "Failed to apply LCD brightness");
    s_brightness = percent;
    ESP_RETURN_ON_ERROR(save_u8(NVS_BRIGHTNESS_KEY, (uint8_t)s_brightness), TAG,
                        "Failed to save LCD brightness");
    return ESP_OK;
}

esp_err_t ui_platform_display_reconfigure_begin(void)
{
    if (!s_started) {
        return ESP_OK;
    }
    return esp_lv_adapter_pause(-1);
}

esp_err_t ui_platform_display_reconfigure_end(void)
{
    if (!s_started) {
        return ESP_OK;
    }
    return esp_lv_adapter_resume();
}

bool ui_platform_display_is_flipped(void)
{
    return s_display_flipped;
}

esp_err_t ui_platform_display_flip_set(bool flipped)
{
    if (flipped == s_display_flipped) {
        return ESP_OK;
    }

    const bool old_flipped = s_display_flipped;
    s_display_flipped = flipped;

    if (s_initialized && s_display) {
        esp_err_t err = ESP_OK;

        if (s_touch) {
            err = esp_lv_adapter_unregister_touch(s_touch);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to unregister touch input: %s", esp_err_to_name(err));
                goto recover;
            }
            s_touch = NULL;
        }
        if (s_display) {
            err = esp_lv_adapter_unregister_display(s_display);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to unregister display: %s", esp_err_to_name(err));
                goto recover;
            }
            s_display = NULL;
        }

        err = register_display_and_touch();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to register flipped display: %s", esp_err_to_name(err));
            goto recover;
        }

    }

    ESP_RETURN_ON_ERROR(save_u8(NVS_DISPLAY_FLIPPED_KEY, flipped ? 1 : 0), TAG,
                        "Failed to save display orientation");
    return ESP_OK;

recover:
    s_display_flipped = old_flipped;
    if (!s_display) {
        esp_err_t restore_err = register_display_and_touch();
        if (restore_err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to restore original display orientation: %s", esp_err_to_name(restore_err));
        }
    } else if (!s_touch) {
        dev_display_lcd_config_t *lcd_cfg = NULL;
        esp_err_t restore_err = esp_board_manager_get_device_config(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD,
                                                                    (void **)&lcd_cfg);
        if (restore_err == ESP_OK) {
            restore_err = register_touch_input(lcd_cfg, get_rotation(lcd_cfg));
        }
        if (restore_err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to restore touch input: %s", esp_err_to_name(restore_err));
        }
    }
    return ESP_FAIL;
}
