#include "prometheus/server_task.hpp"

#include <atomic>

#include "esp_log.h"
#include "sdkconfig.h"
#ifndef CONFIG_IDF_TARGET_ESP8266
#include "esp_task_wdt.h"
#endif

namespace prometheus {

namespace {

std::atomic<bool> g_running{false};  // set and read only: ESP8266 has no instruction for more

#ifdef CONFIG_IDF_TARGET_ESP8266
// The watchdog of its SDK only looks at the idle task, and cannot watch another one.
bool watch_this_task() { return false; }
void unwatch_this_task() {}
void still_alive() {}
#else
bool watch_this_task() { return esp_task_wdt_add(nullptr) == ESP_OK; }
void unwatch_this_task() { esp_task_wdt_delete(nullptr); }
void still_alive() { esp_task_wdt_reset(); }
#endif

// NetworkServer::run(), plus a pause now and then. Under a flood of requests run_once() never blocks, and the
// idle task has to run for the task watchdog not to reset the chip.
bool serve(NetworkServer& server) {
  bool running = server.start();
  TickType_t rested = xTaskGetTickCount();
  while (running && !server.stop_requested()) {
    still_alive();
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
  // The idle task keeps running when this one hangs, in a command for example, so it has to be watched itself.
  const bool watched = watch_this_task();
  while (!serve(server)) {
    ESP_LOGW("server", "trying again in a second");
    vTaskDelay(pdMS_TO_TICKS(1000));
    still_alive();
    if (server.stop_requested()) break;  // start() would forget it
  }
  if (watched) unwatch_this_task();
  g_running = false;
  vTaskDelete(nullptr);
}

}  // namespace

esp_err_t start_server_task(NetworkServer& server, const ServerTaskConfig& config) {
  g_running = true;
  const BaseType_t created =
      xTaskCreate(server_task, "lanot_server", config.stack_size, &server, config.priority, nullptr);
  if (created != pdPASS) g_running = false;
  return created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

bool server_task_running() { return g_running; }

}  // namespace prometheus
