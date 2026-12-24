#include "prometheus_idf/platform.hpp"

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace prometheus {

namespace {

const char* const kTag = "prometheus";

constexpr uint32_t kResetDelayMs = 500;
constexpr uint32_t kResetStack = 4096;  // shutdown handlers, such as the one of WiFi, run on it

void reset_task(void*) {
  vTaskDelay(pdMS_TO_TICKS(kResetDelayMs));
  esp_restart();
}

}  // namespace

IdfPlatform::IdfPlatform() : mutex_(xSemaphoreCreateMutexStatic(&mutex_storage_)) {
  const esp_app_desc_t* app = esp_app_get_description();
  info_.sysname = CONFIG_IDF_TARGET;
  info_.release = app->version;
  info_.version = app->idf_ver;
  info_.machine = "unknown";
  info_.implementation = "ESP-IDF";
  // Core and servers have their own versions in the Python version; here they are always built together.
  info_.server_version = app->version;
  info_.core_version = app->version;
}

uint64_t IdfPlatform::uptime_seconds() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000000; }

bool IdfPlatform::free_space(uint64_t* filesystem_bytes, uint64_t* memory_bytes) {
  *filesystem_bytes = 0;  // nothing is mounted yet
  *memory_bytes = esp_get_free_heap_size();
  return true;
}

void IdfPlatform::request_reset() {
  // A task of its own rather than a timer: shutdown handlers may block, and may need the timer task.
  if (xTaskCreate(reset_task, "reset", kResetStack, nullptr, tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
    esp_restart();  // out of memory: losing the reply is better than not resetting
  }
}

void IdfPlatform::request_stop() {
  stop_requested_ = true;
  if (stop_handler_ != nullptr) stop_handler_(stop_ctx_);
}

void IdfPlatform::log(lanot_log_level_t level, const char* message) {
  switch (level) {
    case LANOT_LOG_ERROR:
      ESP_LOGE(kTag, "%s", message);
      break;
    case LANOT_LOG_WARN:
      ESP_LOGW(kTag, "%s", message);
      break;
    default:
      ESP_LOGI(kTag, "%s", message);
      break;
  }
}

void IdfPlatform::lock() {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  // Every command starts here. One datagram can hold many slow ones, and only a single one that hangs is a fault.
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
}
void IdfPlatform::unlock() { xSemaphoreGive(mutex_); }

}  // namespace prometheus
