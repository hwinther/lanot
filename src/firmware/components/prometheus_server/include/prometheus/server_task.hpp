// Runs a NetworkServer in a FreeRTOS task. ESP-IDF only; nothing else in this component needs FreeRTOS.
#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "prometheus/network_server.hpp"

namespace prometheus {

struct ServerTaskConfig {
  uint32_t stack_size = 8192;  // command handlers run on it too
  UBaseType_t priority = 5;    // below lwIP and WiFi
};

// Call after esp_netif_init(); there does not have to be a connection yet. `server` must live as long as the
// task, which ends after NetworkServer::request_stop() and otherwise starts the server again if it fails. The task
// watchdog resets the chip when a single command takes longer than CONFIG_ESP_TASK_WDT_TIMEOUT_S, except on ESP8266.
esp_err_t start_server_task(NetworkServer& server, const ServerTaskConfig& config = ServerTaskConfig());

// Whether the task of start_server_task() is still there; for a device with one server. NetworkServer::started() can be false while it waits to try
// again. Its memory is free a moment after this turns false.
bool server_task_running();

}  // namespace prometheus
