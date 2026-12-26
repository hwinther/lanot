#include <cinttypes>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "lanot/lanot_drivers.h"
#include "lanot/lanot_net.h"
#include "lanot/lanot_ota.h"
#include "nvs_flash.h"
#include "prometheus/config.hpp"
#include "prometheus/dispatcher.hpp"
#include "prometheus/embedded_page.hpp"
#include "prometheus/local_events.hpp"
#include "prometheus/local_events_task.hpp"
#include "prometheus/modules.hpp"
#include "prometheus/network_server.hpp"
#include "prometheus/node.hpp"
#include "prometheus/server_task.hpp"
#include "prometheus_idf/auth_store.hpp"
#include "prometheus_idf/console.hpp"
#include "prometheus_idf/hal.hpp"
#include "prometheus_idf/name_store.hpp"
#include "prometheus_idf/platform.hpp"
#include "prometheus_idf/stats.hpp"
#include "prometheus_ota/board.hpp"
#include "prometheus_ota/confirm.hpp"
#include "prometheus_ota/update_source.hpp"
#include "sdkconfig.h"
#ifdef LANOT_WITH_BRIDGE /* devices/bridge */
#include "prometheus/bridge.hpp"
#include "prometheus/bridge_task.hpp"
#endif

// Built into the image by CMakeLists.txt, zero terminated. Loading them from the modules partition comes later.
extern const char lanot_board_conf[] asm("_binary_lanot_board_conf_start");
extern const char lanot_device_conf[] asm("_binary_lanot_device_conf_start");

/* Which board this image is for. An update has to be for the same one. */
LANOT_BOARD_RECORD constexpr prometheus::ota::BoardRecord prometheus::ota::kBoardRecord =
    prometheus::ota::board_record(LANOT_BOARD_NAME);
static_assert(prometheus::ota::kBoardRecord.name[0] != '\0',
              "the name of the board profile has over 23 characters, or others than letters, digits, -, _ and .");

static const char *TAG = "lanot";

/* ESP32-C6 only gets built-in modules, so its partition table has no place for others. */
#if CONFIG_IDF_TARGET_ESP32C6
static constexpr bool kHasModulesPartition = false;
#else
static constexpr bool kHasModulesPartition = true;
#endif

static void log_partition(const esp_partition_t *partition)
{
    ESP_LOGI(TAG, "partition %s at 0x%" PRIx32 ", %" PRIu32 " KiB", partition->label, partition->address,
             partition->size / 1024);
}

static void log_config_error(const char *what, const prometheus::ConfigError &error)
{
    ESP_LOGE(TAG, "%s, line %u: %s", what, static_cast<unsigned>(error.line), error.message);
}

static prometheus::ServerOptions server_options()
{
    prometheus::ServerOptions options;
    options.page = prometheus::embedded_page();
    options.is_setup_client = lanot_net_is_setup_client;
    return options;
}

/* Tens of kilobytes, so there is one static instance. */
struct Device {
    prometheus::IdfPlatform platform;
    prometheus::IdfHal hal;
    prometheus::DeviceConfig config;
    prometheus::BoardProfile board;
#ifdef LANOT_WITH_BRIDGE
    prometheus::Node root{"Bridge"};
#else
    prometheus::Node root{"NodeTest"}; /* the class name, which clients see in uname */
#endif
    prometheus::ModuleManager modules{root};
    prometheus::Dispatcher dispatcher{root, platform}; /* one for all servers and the console */
    prometheus::NetworkServer server{dispatcher, root, server_options()};
    bool server_started = false; /* network task only */
};

/* Builds the node tree from the configuration. Errors in it are logged and never fatal: a device with a mistake in
 * its configuration has to stay reachable, so that the mistake can be corrected. */
static void start_core(Device &device)
{
    prometheus::core_init(&device.platform, &device.hal);
    ESP_ERROR_CHECK(lanot_register_builtin_modules());
    ESP_ERROR_CHECK(lanot_net_register());
    ESP_ERROR_CHECK(lanot_ota_register());
    ESP_ERROR_CHECK(lanot_drivers_register());
    ESP_ERROR_CHECK(prometheus::register_local_events());
    ESP_ERROR_CHECK(prometheus::register_stats_command(lanot_net_write_link));
#ifdef LANOT_WITH_BRIDGE
    ESP_ERROR_CHECK(prometheus::register_idf_bridge([] { return !prometheus::ota::image_is_new(); }));
#endif

    prometheus::ConfigError error = {};
    if (device.board.parse(lanot_board_conf, strlen(lanot_board_conf), &error) == LANOT_OK) {
        device.platform.set_machine(device.board.name());
    } else {
        log_config_error("board profile", error);
    }
    if (device.config.parse(lanot_device_conf, strlen(lanot_device_conf), &error) != LANOT_OK) {
        log_config_error("device configuration", error);
    }
    const char *reset_enabled = device.config.get("reset_enabled");
    if (reset_enabled != nullptr) {
        bool enabled = false; /* also when the value makes no sense: whoever wrote it wanted a limit */
        if (!prometheus::parse_bool(reset_enabled, &enabled)) {
            ESP_LOGE(TAG, "reset_enabled is neither true nor false, taking it as false");
        }
        device.dispatcher.set_reset_enabled(enabled);
    }
    /* Logs each module that does not start. No lock needed, no other task uses the core yet. */
    device.modules.load(device.config, device.board);
    ESP_LOGI(TAG, "board %s, %u modules configured", device.board.name(),
             static_cast<unsigned>(device.config.module_count()));
}

/* For the display. The password goes there and to the serial console, never to a command or the log. */
static bool setup_network(prometheus::SetupNetwork *out)
{
    lanot_net_status_t status;
    if (lanot_net_get_status(&status) != LANOT_OK || !status.setup_open ||
        lanot_net_setup_password(out->password, sizeof out->password) != LANOT_OK) {
        return false;
    }
    strlcpy(out->name, status.setup_ssid, sizeof out->name);
    strlcpy(out->address, LANOT_NET_SETUP_ADDRESS ":8080", sizeof out->address);
    return true;
}

/* The display shows sensor values with or without a network. */
static void start_local_events(Device &device)
{
    const uint32_t interval = prometheus::local_events_interval();
    if (interval == 0) {
        return;
    }
    static prometheus::LocalEvents events(device.platform, device.root, interval,
                                           prometheus::local_events_show_setup() ? setup_network : nullptr);
    if (prometheus::start_local_events_task(events) != LANOT_OK) {
        ESP_LOGE(TAG, "no memory to update the display");
    }
}

/* NVS holds the WiFi credentials and the device key, so it is only erased in the two cases where ESP-IDF says that nothing else helps. */
static esp_err_t start_storage(bool new_image)
{
    esp_err_t error = nvs_flash_init();
    if (error != ESP_ERR_NVS_NO_FREE_PAGES && error != ESP_ERR_NVS_NEW_VERSION_FOUND) {
        return error;
    }
    ESP_LOGE(TAG, "cannot use NVS: %s", esp_err_to_name(error));
    if (new_image) {
        /* The previous image could read it, or this one would not have been downloaded. Does not return if there is
         * an image to go back to. */
        ESP_LOGE(TAG, "going back to the previous image");
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
    ESP_LOGE(TAG, "erasing NVS, the WiFi credentials and the device key have to be entered again");
    error = nvs_flash_erase();
    return error == ESP_OK ? nvs_flash_init() : error;
}

/* Runs in the network task. The servers listen on every address and keep their ports when the connection goes away, so
 * they are started once. */
static void on_network(void *ctx, lanot_net_event_t event)
{
    Device &device = *static_cast<Device *>(ctx);
    if (event != LANOT_NET_EVENT_UP && event != LANOT_NET_EVENT_SETUP_OPENED) {
        return;
    }
#ifdef LANOT_WITH_BRIDGE
    prometheus::bridge_radio_started();
#endif
    if (device.server_started || device.platform.stop_requested()) {
        return;
    }
    const esp_err_t error = prometheus::start_server_task(device.server);
    device.server_started = error == ESP_OK;
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "no servers: %s", esp_err_to_name(error));
    }
}

/* For `die`. */
static void stop_server(void *server)
{
    static_cast<prometheus::NetworkServer *>(server)->request_stop();
}

/* Without a network the serial console still works, so nothing here is fatal. */
static void start_network(Device &device, esp_err_t storage)
{
    esp_err_t error = storage;
    if (error == ESP_OK) {
        const char *name = device.config.get("device");
        lanot_net_config_t config = {};
        config.device_name = name != nullptr ? name : "lanot";
        config.power_save = lanot_net_configured_power_save();
        config.callback = on_network;
        config.callback_ctx = &device;
        const prometheus::LockGuard guard(device.platform); /* someone may be typing another name on the console */
        config.own_name = device.dispatcher.name().get();
        error = lanot_net_start(&config);
    }
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "no network: %s", esp_err_to_name(error));
    }
}

#ifdef LANOT_WITH_BRIDGE
static prometheus::Platform *console_platform;

/* Commands of the console alone. The one of the bridge needs the core lock. */
static bool run_local_command(const char *line, lanot_reply_t *reply)
{
    if (lanot_net_local_command(line, reply)) {
        return true;
    }
    prometheus::LockGuard guard(*console_platform);
    return prometheus::bridge_local_command(line, reply);
}

static bool hides_input(const char *line, size_t length)
{
    return lanot_net_hides_input(line, length) || prometheus::bridge_hides_input(line, length);
}
#endif

extern "C" void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "%s %s (%s, ESP-IDF %s)", app->project_name, app->version, CONFIG_IDF_TARGET, app->idf_ver);

    log_partition(esp_ota_get_running_partition());

    const esp_partition_t *modules =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, "modules");
    if (modules != nullptr) {
        log_partition(modules);
    }
    if ((modules != nullptr) != kHasModulesPartition) {
        ESP_LOGE(TAG, "%s modules partition, the flashed partition table does not match this firmware",
                 kHasModulesPartition ? "no" : "unexpected");
    }

    static Device device;
    device.platform.set_stop_handler(stop_server, &device.server);
    start_core(device);

    const bool new_image = prometheus::ota::image_is_new();
    const esp_err_t storage = start_storage(new_image);
    prometheus::start_auth(device.dispatcher, device.config);
    prometheus::start_name(device.dispatcher, [](const char *name) { (void)lanot_net_set_own_name(name); });
    prometheus::ota::start_source();

    /* Before the network, so that it can be used when the network does not start. */
    prometheus::ConsoleHooks hooks;
    hooks.run = lanot_net_local_command;
    hooks.hides_input = lanot_net_hides_input;
#ifdef LANOT_WITH_BRIDGE
    console_platform = &device.platform;
    hooks.run = run_local_command;
    hooks.hides_input = hides_input;
#endif
    static prometheus::SerialConsole console(device.dispatcher, hooks);
    const esp_err_t console_error = console.start();
    if (console_error != ESP_OK) {
        ESP_LOGE(TAG, "no serial console: %s", esp_err_to_name(console_error));
    }

    start_local_events(device);

#ifdef LANOT_WITH_BRIDGE
    if (prometheus::start_bridge_task() != LANOT_OK) {
        ESP_LOGE(TAG, "no memory for the bridge");
    }
#endif

    start_network(device, storage);

    if (new_image) {
        prometheus::ota::confirm_when_working(device.server);
    }
}
