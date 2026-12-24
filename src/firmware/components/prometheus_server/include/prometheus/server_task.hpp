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
  BaseType_t core = tskNO_AFFINITY;
};

// Call after esp_netif_init(); there does not have to be a connection yet. `server` must live as long as the
// task, which ends after NetworkServer::request_stop() and otherwise starts the server again if it fails. The task
// watchdog resets the chip when one command takes longer than CONFIG_ESP_TASK_WDT_TIMEOUT_S.
esp_err_t start_server_task(NetworkServer& server, const ServerTaskConfig& config = ServerTaskConfig());

}  // namespace prometheus
