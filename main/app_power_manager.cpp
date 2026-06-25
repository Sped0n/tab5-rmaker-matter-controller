#include "app_power_manager.h"

#include "ina226.hpp"

#include <dev_ledc_ctrl.h>
#include <driver/ledc.h>
#include <esp_board_manager.h>
#include <esp_board_manager_defs.h>
#include <esp_board_periph.h>
#include <esp_check.h>
#include <esp_console.h>
#include <esp_io_expander.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "power_mgr";

static constexpr uint8_t kTab5Ina226Address = 0x41;
static constexpr float kTab5Ina226ShuntOhm = 0.005f;
static constexpr float kTab5Ina226MaxCurrentA = 8.192f;

static constexpr const char *kTab5PowerExpanderName = "gpio_expander_2";
static constexpr auto kTab5PowerOffSignalPin = IO_EXPANDER_PIN_NUM_4;
static constexpr auto kTab5ChargeQcEnablePin = IO_EXPANDER_PIN_NUM_5;
static constexpr auto kTab5ChargeEnablePin = IO_EXPANDER_PIN_NUM_7;

static constexpr float kBatteryPresentMinV = 5.00f;
static constexpr float kBatteryShutdownLimitV = 6.00f;
static constexpr float kBatteryEmptyV = kBatteryShutdownLimitV;
static constexpr float kBatteryNominalV = 7.40f;
static constexpr float kBatteryChargeDisableV = 8.38f;
static constexpr float kBatteryChargeResumeV = 8.20f;
static constexpr float kBatteryChargeMinA = 0.05f;

static constexpr float kBatteryProbeMinV = kBatteryNominalV;
static constexpr float kBatteryProbeIdleMaxA = 0.03f;
static constexpr float kBatteryProbePresentMinV = kBatteryEmptyV;
static constexpr uint32_t kBatteryProbeDelayMs = 150;
static constexpr uint32_t kBatteryProbeCacheMs = 5000;

static INA226 s_ina226;
static bool s_ina226_started;
static bool s_shutdown_started;
static bool s_charge_enabled;
static esp_io_expander_handle_t s_power_expander;
static bool s_probe_valid;
static bool s_probe_present;
static TickType_t s_probe_tick;

typedef struct {
    app_power_manager_data_t status;
    float voltage_v;
    float current_a;
} battery_sample_t;

typedef struct {
    float voltage_v;
    uint8_t percent;
} battery_soc_point_t;

static constexpr battery_soc_point_t kBatterySocCurve[] = {
    {6.00f, 0},
    {6.60f, 5},
    {7.00f, 10},
    {7.20f, 20},
    {7.34f, 30},
    {7.48f, 40},
    {7.60f, 50},
    {7.70f, 60},
    {7.80f, 70},
    {7.92f, 80},
    {8.06f, 90},
    {8.20f, 95},
    {8.40f, 100},
};

static esp_err_t tab5_get_power_expander(esp_io_expander_handle_t *out)
{
    ESP_RETURN_ON_FALSE(out, ESP_ERR_INVALID_ARG, TAG, "Invalid power expander output handle");

    if (!s_power_expander) {
        ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name(kTab5PowerExpanderName), TAG,
                            "init %s failed", kTab5PowerExpanderName);

        void *handle = NULL;
        ESP_RETURN_ON_ERROR(esp_board_manager_get_device_handle(kTab5PowerExpanderName, &handle), TAG,
                            "get %s handle failed", kTab5PowerExpanderName);
        esp_io_expander_handle_t *expander = (esp_io_expander_handle_t *)handle;
        ESP_RETURN_ON_FALSE(expander && *expander, ESP_ERR_INVALID_STATE, TAG, "%s handle is empty",
                            kTab5PowerExpanderName);
        s_power_expander = *expander;
    }

    *out = s_power_expander;
    return ESP_OK;
}

static esp_err_t tab5_set_charge_enable(bool enable)
{
    esp_io_expander_handle_t expander = NULL;
    ESP_RETURN_ON_ERROR(tab5_get_power_expander(&expander), TAG, "get power expander failed");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_dir(expander, kTab5ChargeEnablePin, IO_EXPANDER_OUTPUT), TAG,
                        "set charge enable pin output failed");
    return esp_io_expander_set_level(expander, kTab5ChargeEnablePin, enable ? 1 : 0);
}

static esp_err_t tab5_set_charge_qc_enable(bool enable)
{
    esp_io_expander_handle_t expander = NULL;
    ESP_RETURN_ON_ERROR(tab5_get_power_expander(&expander), TAG, "get power expander failed");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_dir(expander, kTab5ChargeQcEnablePin, IO_EXPANDER_OUTPUT), TAG,
                        "set QC charge enable pin output failed");
    return esp_io_expander_set_level(expander, kTab5ChargeQcEnablePin, enable ? 0 : 1);
}

static esp_err_t tab5_poweroff(void)
{
    esp_io_expander_handle_t expander = NULL;
    ESP_RETURN_ON_ERROR(tab5_get_power_expander(&expander), TAG, "get power expander failed");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_dir(expander, kTab5PowerOffSignalPin, IO_EXPANDER_OUTPUT), TAG,
                        "set power-off signal pin output failed");

    for (int i = 0; i < 3; ++i) {
        ESP_RETURN_ON_ERROR(esp_io_expander_set_level(expander, kTab5PowerOffSignalPin, 1), TAG,
                            "set power-off signal high failed");
        vTaskDelay(pdMS_TO_TICKS(100));
        ESP_RETURN_ON_ERROR(esp_io_expander_set_level(expander, kTab5PowerOffSignalPin, 0), TAG,
                            "set power-off signal low failed");
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return ESP_OK;
}

static uint8_t battery_percent_from_voltage(float voltage_v)
{
    if (voltage_v <= kBatterySocCurve[0].voltage_v) {
        return kBatterySocCurve[0].percent;
    }

    for (size_t i = 1; i < sizeof(kBatterySocCurve) / sizeof(kBatterySocCurve[0]); ++i) {
        const battery_soc_point_t *low = &kBatterySocCurve[i - 1];
        const battery_soc_point_t *high = &kBatterySocCurve[i];
        if (voltage_v <= high->voltage_v) {
            const float ratio = (voltage_v - low->voltage_v) / (high->voltage_v - low->voltage_v);
            return (uint8_t)(low->percent + ratio * (high->percent - low->percent));
        }
    }

    return 100;
}

static esp_err_t init_ina226(void)
{
    if (s_ina226_started) {
        return ESP_OK;
    }

    i2c_master_bus_handle_t bus = NULL;
    ESP_RETURN_ON_ERROR(esp_board_periph_get_handle(ESP_BOARD_PERIPH_NAME_I2C_MASTER, (void **)&bus), TAG,
                        "get I2C bus failed");
    ESP_RETURN_ON_FALSE(s_ina226.begin(bus, kTab5Ina226Address), ESP_FAIL, TAG, "init INA226 failed");
    ESP_RETURN_ON_FALSE(s_ina226.configure(INA226_AVERAGES_16, INA226_BUS_CONV_TIME_1100US,
                                           INA226_SHUNT_CONV_TIME_1100US, INA226_MODE_SHUNT_BUS_CONT),
                        ESP_FAIL, TAG, "configure INA226 failed");
    ESP_RETURN_ON_FALSE(s_ina226.calibrate(kTab5Ina226ShuntOhm, kTab5Ina226MaxCurrentA), ESP_FAIL, TAG,
                        "calibrate INA226 failed");

    s_ina226_started = true;
    return ESP_OK;
}

static esp_err_t read_ina226(battery_sample_t *sample)
{
    ESP_RETURN_ON_FALSE(sample, ESP_ERR_INVALID_ARG, TAG, "Invalid power data output");
    memset(sample, 0, sizeof(*sample));

    ESP_RETURN_ON_ERROR(init_ina226(), TAG, "init INA226 failed");

    sample->voltage_v = s_ina226.readBusVoltage();
    sample->current_a = s_ina226.readShuntCurrent();
    sample->status.charging = sample->current_a <= -kBatteryChargeMinA;
    sample->status.percent = battery_percent_from_voltage(sample->voltage_v);
    if (sample->status.charging && sample->status.percent >= 100) {
        sample->status.percent = 99;
    }
    sample->status.present = sample->voltage_v >= kBatteryPresentMinV || sample->status.charging;
    return ESP_OK;
}

static bool needs_presence_probe(const battery_sample_t *sample)
{
    return sample && sample->status.present && !sample->status.charging && sample->voltage_v >= kBatteryProbeMinV &&
           fabsf(sample->current_a) <= kBatteryProbeIdleMaxA;
}

static void mark_battery_absent(battery_sample_t *sample)
{
    sample->status.present = false;
    sample->status.charging = false;
    sample->status.percent = 0;
}

static esp_err_t probe_battery_presence(battery_sample_t *sample)
{
    if (!needs_presence_probe(sample)) {
        return ESP_OK;
    }

    const TickType_t now = xTaskGetTickCount();
    if (s_probe_valid && (now - s_probe_tick) < pdMS_TO_TICKS(kBatteryProbeCacheMs)) {
        if (!s_probe_present) {
            mark_battery_absent(sample);
        }
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(tab5_set_charge_enable(false), TAG, "disable charger for battery probe failed");
    vTaskDelay(pdMS_TO_TICKS(kBatteryProbeDelayMs));

    battery_sample_t probe = {0};
    esp_err_t probe_ret = read_ina226(&probe);
    ESP_RETURN_ON_ERROR(tab5_set_charge_enable(s_charge_enabled), TAG, "restore charger after battery probe failed");
    ESP_RETURN_ON_ERROR(probe_ret, TAG, "read INA226 during battery probe failed");

    s_probe_tick = xTaskGetTickCount();
    s_probe_valid = true;
    s_probe_present = probe.voltage_v >= kBatteryProbePresentMinV;
    if (!s_probe_present) {
        mark_battery_absent(sample);
    }
    return ESP_OK;
}

static void shutdown_if_battery_low(const battery_sample_t *sample)
{
    if (sample->status.present && !sample->status.charging && sample->voltage_v <= kBatteryShutdownLimitV) {
        app_power_manager_shutdown("low battery");
    }
}

static esp_err_t update_charge_enable(const battery_sample_t *sample)
{
    if (!sample->status.present) {
        return ESP_OK;
    }
    if (s_charge_enabled && sample->voltage_v >= kBatteryChargeDisableV) {
        ESP_RETURN_ON_ERROR(tab5_set_charge_enable(false), TAG, "disable charger at full battery failed");
        s_charge_enabled = false;
    } else if (!s_charge_enabled && sample->voltage_v <= kBatteryChargeResumeV) {
        ESP_RETURN_ON_ERROR(tab5_set_charge_enable(true), TAG, "enable charger after battery drop failed");
        s_charge_enabled = true;
    }
    return ESP_OK;
}

static esp_err_t read_battery_sample(battery_sample_t *sample)
{
    ESP_RETURN_ON_ERROR(read_ina226(sample), TAG, "read INA226 failed");
    ESP_RETURN_ON_ERROR(probe_battery_presence(sample), TAG, "probe battery presence failed");
    ESP_RETURN_ON_ERROR(update_charge_enable(sample), TAG, "update charger enable failed");
    shutdown_if_battery_low(sample);
    return ESP_OK;
}

static int battery_status_command(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    battery_sample_t sample = {0};
    esp_err_t err = read_battery_sample(&sample);
    if (err != ESP_OK) {
        printf("battery: read failed: %s\n", esp_err_to_name(err));
        return err;
    }

    const float charge_current_a = sample.current_a < 0.0f ? -sample.current_a : 0.0f;
    printf("present=%d charging=%d charge_enabled=%d percent=%u voltage=%.3fV current=%.3fA charge_current=%.3fA\n",
           sample.status.present, sample.status.charging, s_charge_enabled, (unsigned)sample.status.percent,
           sample.voltage_v, sample.current_a, charge_current_a);
    return ESP_OK;
}

static esp_err_t register_battery_command(void)
{
    const esp_console_cmd_t cmd = {
        .command = "battery",
        .help = "Print battery status",
        .hint = NULL,
        .func = &battery_status_command,
    };
    return esp_console_cmd_register(&cmd);
}

static void backlight_off(void)
{
    periph_ledc_handle_t *ledc_handle = NULL;
    dev_ledc_ctrl_config_t *dev_ledc_cfg = NULL;
    periph_ledc_config_t *ledc_config = NULL;

    if (esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS,
                                            (void **)&ledc_handle) != ESP_OK ||
        esp_board_manager_get_device_config(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS,
                                            (void **)&dev_ledc_cfg) != ESP_OK ||
        !dev_ledc_cfg || !dev_ledc_cfg->ledc_name ||
        esp_board_periph_get_config(dev_ledc_cfg->ledc_name, (void **)&ledc_config) != ESP_OK ||
        !ledc_config) {
        return;
    }
    (void)ledc_set_duty(ledc_handle->speed_mode, ledc_handle->channel, 0);
    (void)ledc_update_duty(ledc_handle->speed_mode, ledc_handle->channel);
}

esp_err_t app_power_manager_read_battery(app_power_manager_data_t *out)
{
    ESP_RETURN_ON_FALSE(out, ESP_ERR_INVALID_ARG, TAG, "Invalid power data output");

    battery_sample_t sample = {0};
    ESP_RETURN_ON_ERROR(read_battery_sample(&sample), TAG, "read battery sample failed");
    *out = sample.status;
    return ESP_OK;
}

void app_power_manager_shutdown(const char *reason)
{
    if (s_shutdown_started) {
        return;
    }
    s_shutdown_started = true;
    ESP_LOGW(TAG, "Powering off: %s", reason ? reason : "unspecified");

    (void)tab5_poweroff();
    backlight_off();
    (void)esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_deep_sleep_start();
}

esp_err_t app_power_manager_start(void)
{
    ESP_RETURN_ON_ERROR(tab5_set_charge_qc_enable(true), TAG, "enable charger QC path failed");
    ESP_RETURN_ON_ERROR(tab5_set_charge_enable(true), TAG, "enable charger path failed");
    s_charge_enabled = true;
    ESP_RETURN_ON_ERROR(init_ina226(), TAG, "init INA226 failed");
    ESP_RETURN_ON_ERROR(register_battery_command(), TAG, "register battery command failed");
    return ESP_OK;
}
