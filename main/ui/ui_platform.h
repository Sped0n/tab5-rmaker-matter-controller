#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stdint.h>

#define UI_PLATFORM_BRIGHTNESS_MIN  50
#define UI_PLATFORM_BRIGHTNESS_MAX  100
#define UI_PLATFORM_BRIGHTNESS_STEP 10

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t ui_platform_init(void);
esp_err_t ui_platform_start(void);
void ui_refresh_now(void);
void ui_acquire(void);
bool ui_try_acquire(uint32_t timeout_ms);
void ui_release(void);
int ui_platform_brightness_get(void);
esp_err_t ui_platform_brightness_set(int percent);
esp_err_t ui_platform_display_reconfigure_begin(void);
esp_err_t ui_platform_display_reconfigure_end(void);
bool ui_platform_display_is_flipped(void);
esp_err_t ui_platform_display_flip_set(bool flipped);

#ifdef __cplusplus
}
#endif
