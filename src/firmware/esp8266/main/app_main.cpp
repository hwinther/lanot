// nodetest on ESP8266, the counterpart of devices/nodetest/main/app_main.cpp.
#include <cstring>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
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
#include "prometheus_esp8266/hal.hpp"
#include "prometheus_esp8266/platform.hpp"
#include "prometheus_idf/auth_store.hpp"
#include "prometheus_idf/console.hpp"
#include "prometheus_idf/name_store.hpp"
#include "prometheus_idf/stats.hpp"
#include "prometheus_ota/board.hpp"
#include "prometheus_ota/confirm.hpp"
#include "prometheus_ota/update_esp8266.hpp"
#include "prometheus_ota/update_source.hpp"
#include "sdkconfig.h"

// Built into the image by CMakeLists.txt, zero terminated.
extern const char lanot_board_conf[] asm("_binary_lanot_board_conf_start");
extern const char lanot_device_conf[] asm("_binary_lanot_device_conf_start");

// Which board this image is for. An update has to be for the same one.
LANOT_BOARD_RECORD constexpr prometheus::ota::BoardRecord prometheus::ota::kBoardRecord =
    prometheus::ota::board_record(LANOT_BOARD_NAME);
static_assert(prometheus::ota::kBoardRecord.name[0] != '\0',
              "the name of the board profile has over 23 characters, or others than letters, digits, -, _ and .");

namespace {

const char* const kTag = "lanot";

constexpr uint32_t kServerStack = 6144;  // 8192 by default. `stats` tells what is left of it

prometheus::ServerOptions server_options() {
  prometheus::ServerOptions options;
  options.page = prometheus::embedded_page();
  options.is_setup_client = lanot_net_is_setup_client;
  return options;
}

struct Device {
  prometheus::Esp8266Platform platform;
  prometheus::Esp8266Hal hal;
  prometheus::DeviceConfig config;
  prometheus::BoardProfile board;
  prometheus::Node root{"NodeTest"};  // the class name, which clients see in uname
  prometheus::ModuleManager modules{root};
  prometheus::Dispatcher dispatcher{root, platform};  // one for all servers and the console
  prometheus::NetworkServer server{dispatcher, root, server_options()};
  bool server_started = false;  // network task only
};

void log_memory(const char* when) {
  ESP_LOGI(kTag, "%s: %u bytes of data memory free, %u at the lowest", when, heap_caps_get_free_size(MALLOC_CAP_8BIT),
           heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
}

void log_config_error(const char* what, const prometheus::ConfigError& error) {
  ESP_LOGE(kTag, "%s, line %u: %s", what, static_cast<unsigned>(error.line), error.message);
}

// Builds the node tree from the configuration. Errors in it are logged and never fatal: a device with a mistake in its
// configuration has to stay reachable, so that the mistake can be corrected.
void start_core(Device& device) {
  prometheus::core_init(&device.platform, &device.hal);
  ESP_ERROR_CHECK(lanot_register_builtin_modules());
  ESP_ERROR_CHECK(lanot_net_register());
  ESP_ERROR_CHECK(lanot_drivers_register());
  ESP_ERROR_CHECK(prometheus::register_local_events());
  ESP_ERROR_CHECK(lanot_ota_register());
  ESP_ERROR_CHECK(prometheus::register_stats_command(lanot_net_write_link));

  prometheus::ConfigError error = {};
  if (device.board.parse(lanot_board_conf, strlen(lanot_board_conf), &error) == LANOT_OK) {
    device.platform.set_machine(device.board.name());
  } else {
    log_config_error("board profile", error);
  }
  if (device.config.parse(lanot_device_conf, strlen(lanot_device_conf), &error) != LANOT_OK) {
    log_config_error("device configuration", error);
  }
  // Logs each module that does not start. No lock needed, no other task uses the core yet.
  device.modules.load(device.config, device.board);
  ESP_LOGI(kTag, "board %s, %u modules configured", device.board.name(),
           static_cast<unsigned>(device.config.module_count()));
}

// For the display. The password goes there and to the serial console, never to a command or the log.
bool setup_network(prometheus::SetupNetwork* out) {
  lanot_net_status_t status;
  if (lanot_net_get_status(&status) != LANOT_OK || !status.setup_open ||
      lanot_net_setup_password(out->password, sizeof out->password) != LANOT_OK) {
    return false;
  }
  strlcpy(out->name, status.setup_ssid, sizeof out->name);
  strlcpy(out->address, LANOT_NET_SETUP_ADDRESS ":8080", sizeof out->address);
  return true;
}

// The display shows sensor values with or without a network. The task is there without a display too: `rescan` can find one.
void start_local_events(Device& device) {
  const uint32_t interval = prometheus::local_events_interval();
  if (interval == 0) return;
  static prometheus::LocalEvents events(device.platform, device.root, interval,
                                        prometheus::local_events_show_setup() ? setup_network : nullptr);
  if (prometheus::start_local_events_task(events) != LANOT_OK) ESP_LOGE(kTag, "no memory to update the display");
}

// NVS holds the WiFi credentials and the device key, so it is only erased in the two cases where the SDK says that nothing else helps.
esp_err_t start_storage() {
  esp_err_t error = nvs_flash_init();
  if (error != ESP_ERR_NVS_NO_FREE_PAGES && error != ESP_ERR_NVS_NEW_VERSION_FOUND) return error;
  ESP_LOGE(kTag, "cannot use NVS (%s), erasing it. The WiFi credentials and the device key have to be entered again",
           esp_err_to_name(error));
  error = nvs_flash_erase();
  return error == ESP_OK ? nvs_flash_init() : error;
}

esp_err_t start_servers(Device& device) {
  if (prometheus::server_task_running()) return ESP_OK;
  prometheus::ServerTaskConfig config;
  config.stack_size = kServerStack;
  return prometheus::start_server_task(device.server, config);
}

// For an update, which stops the servers while it runs and starts them again if it does not end with a restart. Servers
// that `die` has stopped stay that way.
prometheus::ota::Servers servers_for_update(Device& device) {
  prometheus::ota::Servers servers = {};
  servers.stop = [](void* ctx) { static_cast<Device*>(ctx)->server.request_stop(); };
  servers.stopped = [](void*) { return !prometheus::server_task_running(); };
  servers.start = [](void* ctx) {
    Device& device = *static_cast<Device*>(ctx);
    return device.platform.stop_requested() || start_servers(device) == ESP_OK;
  };
  servers.ctx = &device;
  return servers;
}

// Runs in the network task. The servers listen on every address and keep their ports when the connection goes away, so
// they are started once.
void on_network(void* ctx, lanot_net_event_t event) {
  Device& device = *static_cast<Device*>(ctx);
  if (event != LANOT_NET_EVENT_UP && event != LANOT_NET_EVENT_SETUP_OPENED) return;
  if (!device.server_started && !device.platform.stop_requested()) {
    const esp_err_t error = start_servers(device);
    device.server_started = error == ESP_OK;
    if (error != ESP_OK) ESP_LOGE(kTag, "no servers: %s", esp_err_to_name(error));
  }
  log_memory(event == LANOT_NET_EVENT_UP ? "connected" : "setup network open");
}

// For `die`.
void stop_server(void* server) { static_cast<prometheus::NetworkServer*>(server)->request_stop(); }

// Without a network the serial console still works, so nothing here is fatal.
void start_network(Device& device, esp_err_t storage) {
  esp_err_t error = storage;
  if (error == ESP_OK) {
    const char* name = device.config.get("device");
    lanot_net_config_t config = {};
    config.device_name = name != nullptr ? name : "lanot";
    config.power_save = lanot_net_configured_power_save();
    config.callback = on_network;
    config.callback_ctx = &device;
    const prometheus::LockGuard guard(device.platform);  // someone may be typing another name on the console
    config.own_name = device.dispatcher.name().get();
    error = lanot_net_start(&config);
  }
  if (error != ESP_OK) ESP_LOGE(kTag, "no network: %s", esp_err_to_name(error));
}

}  // namespace

extern "C" void app_main(void) {
  const esp_app_desc_t* app = esp_ota_get_app_description();
  ESP_LOGI(kTag, "%s %s (%s, SDK %s)", app->project_name, app->version, CONFIG_IDF_TARGET, app->idf_ver);
  const esp_partition_t* running = esp_ota_get_running_partition();
  ESP_LOGI(kTag, "partition %s at 0x%x, reset reason %d", running->label, running->address, esp_reset_reason());
  log_memory("start");

  // Before anything that a bad update could break
  const esp_err_t storage = start_storage();
  prometheus::ota::start_trial();

  static Device device;  // kilobytes, too large for a stack
  device.platform.set_stop_handler(stop_server, &device.server);
  prometheus::ota::set_servers(servers_for_update(device));
  start_core(device);
  prometheus::start_auth(device.dispatcher, device.config);
  prometheus::start_name(device.dispatcher, [](const char* name) { (void)lanot_net_set_own_name(name); });
  prometheus::ota::start_source();

  // Before the network, so that it can be used when the network does not start.
  prometheus::ConsoleHooks hooks;
  hooks.run = lanot_net_local_command;
  hooks.hides_input = lanot_net_hides_input;
  static prometheus::SerialConsole console(device.dispatcher, hooks);
  const esp_err_t console_error = console.start();
  if (console_error != ESP_OK) ESP_LOGE(kTag, "no serial console: %s", esp_err_to_name(console_error));

  start_local_events(device);
  start_network(device, storage);

  if (prometheus::ota::image_is_new()) prometheus::ota::confirm_when_working(device.server);
}
