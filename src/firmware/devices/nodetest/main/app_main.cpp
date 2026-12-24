#include <cinttypes>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "prometheus/config.hpp"
#include "prometheus/dispatcher.hpp"
#include "prometheus/modules.hpp"
#include "prometheus/node.hpp"
#include "prometheus_idf/console.hpp"
#include "prometheus_idf/hal.hpp"
#include "prometheus_idf/platform.hpp"
#include "sdkconfig.h"

// Built into the image by CMakeLists.txt, zero terminated. Loading them from the modules partition comes later.
extern const char lanot_board_conf[] asm("_binary_lanot_board_conf_start");
extern const char lanot_device_conf[] asm("_binary_lanot_device_conf_start");

static const char *TAG = "lanot";

static void log_partition(const esp_partition_t *partition)
{
    ESP_LOGI(TAG, "partition %s at 0x%" PRIx32 ", %" PRIu32 " KiB", partition->label, partition->address,
             partition->size / 1024);
}

static void log_config_error(const char *what, const prometheus::ConfigError &error)
{
    ESP_LOGE(TAG, "%s, line %u: %s", what, static_cast<unsigned>(error.line), error.message);
}

/* Several kilobytes, so there is one static instance. */
struct Device {
    prometheus::IdfPlatform platform;
    prometheus::IdfHal hal;
    prometheus::DeviceConfig config;
    prometheus::BoardProfile board;
    prometheus::Node root{"NodeTest"}; /* the class name, which clients see in uname */
    prometheus::ModuleManager modules{root};
    prometheus::Dispatcher dispatcher{root, platform}; /* one for all servers and the console */
};

/* Builds the node tree from the configuration. Errors in it are logged and never fatal: a device with a mistake in
 * its configuration has to stay reachable, so that the mistake can be corrected. */
static void start_core(Device &device)
{
    prometheus::core_init(&device.platform, &device.hal);
    ESP_ERROR_CHECK(lanot_register_builtin_modules());

    prometheus::ConfigError error = {};
    if (device.board.parse(lanot_board_conf, strlen(lanot_board_conf), &error) == LANOT_OK) {
        device.platform.set_machine(device.board.name());
    } else {
        log_config_error("board profile", error);
    }
    if (device.config.parse(lanot_device_conf, strlen(lanot_device_conf), &error) != LANOT_OK) {
        log_config_error("device configuration", error);
    }
    /* Logs each module that does not start. No lock needed, no other task uses the core yet. */
    device.modules.load(device.config, device.board);
    ESP_LOGI(TAG, "board %s, %u modules configured", device.board.name(),
             static_cast<unsigned>(device.config.module_count()));
}

extern "C" void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "%s %s (%s, ESP-IDF %s)", app->project_name, app->version, CONFIG_IDF_TARGET, app->idf_ver);

    log_partition(esp_ota_get_running_partition());

    const esp_partition_t *modules =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, "modules");
    if (modules != nullptr) {
        log_partition(modules);
    } else {
        ESP_LOGE(TAG, "no modules partition, the flashed partition table does not match this firmware");
    }

    static Device device;
    start_core(device);

    /* The network and the servers are to start here, on device.dispatcher. */

    static prometheus::SerialConsole console(device.dispatcher);
    const esp_err_t console_error = console.start();
    if (console_error != ESP_OK) {
        ESP_LOGE(TAG, "no serial console: %s", esp_err_to_name(console_error));
    }

    /* With rollback enabled, an image started for the first time after OTA is rolled back at the next reset unless
     * it is confirmed here. Booting is all this app is checked for; once there is a network, confirm only when it
     * is up. */
    ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
}
