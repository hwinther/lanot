#include "prometheus_esp8266/platform.hpp"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace prometheus {

namespace {

const char* const kTag = "prometheus";

constexpr uint32_t kResetDelayMs = 500;
constexpr uint32_t kResetStack = 3072;  // shutdown handlers, such as the one of WiFi, run on it

void reset_task(void*) {
  vTaskDelay(pdMS_TO_TICKS(kResetDelayMs));
  esp_restart();
}

}  // namespace

int64_t esp8266_time_us() {
  portENTER_CRITICAL();
  const int64_t now = esp_timer_get_time();
  portEXIT_CRITICAL();
  return now;
}

Esp8266Platform::Esp8266Platform() : mutex_(xSemaphoreCreateMutex()) {
  configASSERT(mutex_ != nullptr);
  const esp_app_desc_t* app = esp_ota_get_app_description();
  info_.sysname = CONFIG_IDF_TARGET;
  info_.release = app->version;
  info_.version = app->idf_ver;
  info_.machine = "unknown";
  info_.implementation = "ESP8266_RTOS_SDK";
  // Core and servers have their own versions in the Python version; here they are always built together.
  info_.server_version = app->version;
  info_.core_version = app->version;
}

uint64_t Esp8266Platform::uptime_seconds() { return static_cast<uint64_t>(esp8266_time_us()) / 1000000; }

bool Esp8266Platform::free_space(uint64_t* filesystem_bytes, uint64_t* memory_bytes) {
  *filesystem_bytes = 0;  // nothing is mounted yet
  // Not esp_get_free_heap_size(): it counts instruction RAM too, which only takes whole words and is no use for buffers
  *memory_bytes = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  return true;
}

void Esp8266Platform::request_reset() {
  // A task of its own rather than a timer: shutdown handlers may block, and may need the timer task.
  if (xTaskCreate(reset_task, "reset", kResetStack, nullptr, tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
    esp_restart();  // out of memory: losing the reply is better than not resetting
  }
}

void Esp8266Platform::request_stop() {
  stop_requested_ = true;
  if (stop_handler_ != nullptr) stop_handler_(stop_ctx_);
}

void Esp8266Platform::log(lanot_log_level_t level, const char* message) {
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

void Esp8266Platform::lock() { xSemaphoreTake(mutex_, portMAX_DELAY); }
void Esp8266Platform::unlock() { xSemaphoreGive(mutex_); }

}  // namespace prometheus
