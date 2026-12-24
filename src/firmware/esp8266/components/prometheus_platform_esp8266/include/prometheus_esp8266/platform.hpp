// The Platform interface of the core on ESP8266_RTOS_SDK.
#pragma once

#include <atomic>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "prometheus/platform.hpp"

namespace prometheus {

// esp_timer_get_time() adds up two values that the tick interrupt changes, so this keeps interrupts out while it reads.
// Not for interrupt handlers.
int64_t esp8266_time_us();

class Esp8266Platform final : public Platform {
 public:
  Esp8266Platform();
  Esp8266Platform(const Esp8266Platform&) = delete;
  Esp8266Platform& operator=(const Esp8266Platform&) = delete;

  // The board name shown by `uname`. Not copied. Set it before other tasks use the platform.
  void set_machine(const char* machine) { info_.machine = machine; }

  // Called by `die`, to tell the servers to stop. It runs with the core lock held, in the task of whoever sent the
  // command, so it must only leave a message. Set it before other tasks use the platform.
  void set_stop_handler(void (*handler)(void* ctx), void* ctx) {
    stop_handler_ = handler;
    stop_ctx_ = ctx;
  }
  // `die` has been called. Servers must not be started after that.
  bool stop_requested() const { return stop_requested_; }

  const SystemInfo& info() override { return info_; }
  uint64_t uptime_seconds() override;
  bool free_space(uint64_t* filesystem_bytes, uint64_t* memory_bytes) override;
  void request_reset() override;
  void request_stop() override;
  void log(lanot_log_level_t level, const char* message) override;
  void lock() override;
  void unlock() override;

 private:
  SystemInfo info_;
  SemaphoreHandle_t mutex_;
  std::atomic<bool> stop_requested_{false};
  void (*stop_handler_)(void* ctx) = nullptr;
  void* stop_ctx_ = nullptr;
};

}  // namespace prometheus
