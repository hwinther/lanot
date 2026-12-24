#include "prometheus/server_task.hpp"

#include "esp_log.h"

namespace prometheus {

namespace {

// NetworkServer::run(), plus a pause now and then. Under a flood of requests run_once() never blocks, and the
// idle task has to run for the task watchdog not to reset the chip.
bool serve(NetworkServer& server) {
  bool running = server.start();
  TickType_t rested = xTaskGetTickCount();
  while (running && !server.stop_requested()) {
    running = server.run_once(500);
    if (xTaskGetTickCount() - rested >= pdMS_TO_TICKS(100)) {
      vTaskDelay(1);
      rested = xTaskGetTickCount();
    }
  }
  server.stop();
  return running;
}

void server_task(void* argument) {
  NetworkServer& server = *static_cast<NetworkServer*>(argument);
  while (!serve(server)) {
    ESP_LOGW("server", "trying again in a second");
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (server.stop_requested()) break;  // start() would forget it
  }
  vTaskDelete(nullptr);
}

}  // namespace

esp_err_t start_server_task(NetworkServer& server, const ServerTaskConfig& config) {
  const BaseType_t created = xTaskCreatePinnedToCore(server_task, "lanot_server", config.stack_size, &server,
                                                     config.priority, nullptr, config.core);
  return created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

}  // namespace prometheus
