// A battery node. The chip runs this from the start each time it wakes up, for some tens of milliseconds, and nothing but
// `retained` is left from the time before.
#include <cinttypes>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "prometheus/battery_config.hpp"
#include "prometheus/battery_node.hpp"
#include "prometheus/climate.hpp"
#include "prometheus/config.hpp"
#include "prometheus/low_power_idf.hpp"
#include "prometheus_idf/hal.hpp"
#include "prometheus_idf/platform.hpp"
#include "sdkconfig.h"

// Built into the image by CMakeLists.txt, zero terminated.
extern const char lanot_board_conf[] asm("_binary_lanot_board_conf_start");
extern const char lanot_device_conf[] asm("_binary_lanot_device_conf_start");

static const char *TAG = "lanot";

RTC_DATA_ATTR static prometheus::RetainedState retained;

/* A mistake in the configuration shows here for a while, and then the node sleeps until someone resets it: it would drain
 * the battery otherwise. */
static constexpr int kErrorRepeats = 15;
static constexpr uint32_t kErrorIntervalMs = 2000;

struct Device {
    prometheus::IdfPlatform platform;
    prometheus::IdfHal hal; /* the I2C bus and the antenna switch */
    prometheus::IdfLowPowerHal low_power;
    prometheus::DeviceConfig config;
    prometheus::BoardProfile board;
    prometheus::BatteryConfig node;
};

[[noreturn]] static void give_up(Device &device, const char *what, const char *message, size_t line)
{
    for (int i = 0; i < kErrorRepeats; ++i) {
        if (line != 0) {
            ESP_LOGE(TAG, "%s, line %u: %s", what, static_cast<unsigned>(line), message);
        } else {
            ESP_LOGE(TAG, "%s: %s", what, message);
        }
        device.hal.delay_ms(kErrorIntervalMs);
    }
    prometheus::SleepPlan plan = {};
    plan.wake_at_us = prometheus::SleepPlan::kNever;
    device.low_power.deep_sleep(plan);
}

static void read_configuration(Device &device)
{
    prometheus::ConfigError error = {};
    if (device.board.parse(lanot_board_conf, strlen(lanot_board_conf), &error) != LANOT_OK) {
        give_up(device, "board profile", error.message, error.line);
    }
    if (device.config.parse(lanot_device_conf, strlen(lanot_device_conf), &error) != LANOT_OK) {
        give_up(device, "configuration", error.message, error.line);
    }
    prometheus::BatteryConfigError problem;
    if (prometheus::load_battery_config(device.config, device.board, prometheus::kEsp32C6Pins, &device.node,
                                        &problem) != LANOT_OK) {
        give_up(device, "configuration", problem.message, 0);
    }
}

extern "C" void app_main(void)
{
    static Device device;
    prometheus::core_init(&device.platform, &device.hal);
    read_configuration(device);

    /* Only errors are logged otherwise, see sdkconfig.defaults */
    if (device.node.awake_ms > 0) {
        esp_log_level_set("*", ESP_LOG_INFO);
    }
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "%s %s, board %s, room %s", app->project_name, app->version, device.board.name(), device.node.room);

    /* Whatever hangs from here on ends in a reset, not in an empty battery */
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));

    prometheus::ClimateSensor climate(device.config, static_cast<size_t>(device.node.climate_section), device.board);
    prometheus::BatteryNode node(device.low_power, device.node, retained,
                                 device.node.climate_section >= 0 ? &climate : nullptr);
    const prometheus::SleepPlan plan = node.wake_up();

    ESP_ERROR_CHECK(esp_task_wdt_delete(nullptr));
    ESP_LOGI(TAG, "awake for %" PRId64 " ms, the timer is set for %" PRId64 " s from now", esp_timer_get_time() / 1000,
             (plan.wake_at_us - device.low_power.now_us()) / 1000000);
    if (device.node.awake_ms > 0) {
        device.hal.delay_ms(device.node.awake_ms);
    }
    device.low_power.deep_sleep(plan);
}
