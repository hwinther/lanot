// A battery node. The chip runs this from the start each time it wakes up, for some tens of milliseconds, and nothing but
// `retained` and `stored_conf` are left from the time before.
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "prometheus/battery_config.hpp"
#include "prometheus/battery_node.hpp"
#include "prometheus/climate.hpp"
#include "prometheus/config.hpp"
#include "prometheus/low_power_idf.hpp"
#include "prometheus/node_update_idf.hpp"
#include "prometheus/node_updater.hpp"
#include "prometheus_idf/hal.hpp"
#include "prometheus_idf/platform.hpp"
#include "prometheus_ota/board.hpp"
#include "sdkconfig.h"

// Built into the image by CMakeLists.txt, zero terminated.
extern const char lanot_board_conf[] asm("_binary_lanot_board_conf_start");
extern const char lanot_device_conf[] asm("_binary_lanot_device_conf_start");

/* Which board this image is for. An update has to be for the same one. */
LANOT_BOARD_RECORD constexpr prometheus::ota::BoardRecord prometheus::ota::kBoardRecord =
    prometheus::ota::board_record(LANOT_BOARD_NAME);
static_assert(prometheus::ota::kBoardRecord.name[0] != '\0',
              "the name of the board profile has over 23 characters, or others than letters, digits, -, _ and .");

static const char *TAG = "lanot";

RTC_DATA_ATTR static prometheus::RetainedState retained;
/* From NVS, read once after a reset, so that a wake-up without a message does not need NVS. */
RTC_DATA_ATTR static char stored_conf[prometheus::kMaxConfigText + 1];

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
    if (prometheus::image_on_trial()) {
        prometheus::go_back_to_previous_image(); /* it had a configuration that works */
    }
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

/* The one in the image, or the stored one when that is only an example. Returns the text of the one in the image if it is
 * used. */
static const char *read_configuration(Device &device)
{
    prometheus::ConfigError error = {};
    if (device.board.parse(lanot_board_conf, strlen(lanot_board_conf), &error) != LANOT_OK) {
        give_up(device, "board profile", error.message, error.line);
    }
    if (!retained.initialised) {
        prometheus::load_stored_config(stored_conf, sizeof stored_conf);
    }
    const char *const texts[] = {lanot_device_conf, stored_conf};
    prometheus::BatteryConfigError problems[2];
    const int used = prometheus::load_first_config(texts, 2, device.board, prometheus::kEsp32C6Pins, &device.config,
                                                   &device.node, problems);
    if (used < 0) {
        const bool stored = problems[1].message[0] != '\0';
        give_up(device, stored ? "stored configuration" : "configuration", problems[stored ? 1 : 0].message, 0);
    }
    return used == 0 ? lanot_device_conf : nullptr;
}

extern "C" void app_main(void)
{
    static Device device;
    prometheus::core_init(&device.platform, &device.hal);
    const char *const built_in_conf = read_configuration(device);

    /* Only errors are logged otherwise, see sdkconfig.defaults */
    if (device.node.awake_ms > 0) {
        esp_log_level_set("*", ESP_LOG_INFO);
    }
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "%s %s, board %s, room %s, %s configuration", app->project_name, app->version, device.board.name(),
             device.node.room, built_in_conf != nullptr ? "built-in" : "stored");

    /* Whatever hangs from here on ends in a reset, not in an empty battery */
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));

    prometheus::ClimateSensor climate(device.config, static_cast<size_t>(device.node.climate_section), device.board);
    uint8_t mac[6] = {};
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    char id[13];
    snprintf(id, sizeof id, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    const prometheus::NodeIdentity identity = {id, prometheus::ota::kBoardRecord.name, app->version};
    prometheus::IdfUpdateHal update_hal(device.low_power, built_in_conf);
    prometheus::NodeUpdater updater(device.low_power, update_hal, device.node, identity, retained.update);
    prometheus::BatteryNode node(device.low_power, device.node, retained,
                                 device.node.climate_section >= 0 ? &climate : nullptr, &updater);
    const prometheus::SleepPlan plan = node.wake_up();

    ESP_ERROR_CHECK(esp_task_wdt_delete(nullptr));
    ESP_LOGI(TAG, "awake for %" PRId64 " ms, the timer is set for %" PRId64 " s from now", esp_timer_get_time() / 1000,
             (plan.wake_at_us - device.low_power.now_us()) / 1000000);
    if (device.node.awake_ms > 0) {
        device.hal.delay_ms(device.node.awake_ms);
    }
    device.low_power.deep_sleep(plan);
}
