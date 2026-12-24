// What the core needs from the platform. The firmware implements these on ESP-IDF, the tests fake them.
#pragma once

#include <cstdint>

#include "lanot/lanot_core.h"

namespace prometheus {

// Answers for `uname` and `version`. Strings live as long as the platform object.
struct SystemInfo {
  const char* sysname;
  const char* release;
  const char* version;
  const char* machine;
  const char* implementation;  // "MicroPython" in the Python version
  const char* server_version;
  const char* core_version;
};

class Platform {
 public:
  virtual const SystemInfo& info() = 0;
  virtual uint64_t uptime_seconds() = 0;
  // False when the platform cannot tell.
  virtual bool free_space(uint64_t* filesystem_bytes, uint64_t* memory_bytes) = 0;

  // `reset` and `die`. Both return at once: the reply has been written to the sink but not sent yet,
  // so the actual reset has to happen a moment later.
  virtual void request_reset() = 0;
  virtual void request_stop() = 0;

  virtual void log(lanot_log_level_t level, const char* message) = 0;

  // One lock around command handling, so servers can run in separate tasks. Not taken recursively.
  virtual void lock() {}
  virtual void unlock() {}

 protected:
  ~Platform() = default;
};

class Hal {
 public:
  virtual lanot_err_t gpio_mode(int gpio, lanot_gpio_mode_t mode) = 0;
  virtual lanot_err_t gpio_write(int gpio, bool level) = 0;
  virtual lanot_err_t gpio_read(int gpio, bool* level) = 0;
  virtual lanot_err_t adc_read(int gpio, int32_t* value) = 0;

 protected:
  ~Hal() = default;
};

// Call once at startup, before anything else. Registered modules are kept.
void core_init(Platform* platform, Hal* hal);

class LockGuard {
 public:
  explicit LockGuard(Platform& platform) : platform_(platform) { platform_.lock(); }
  ~LockGuard() { platform_.unlock(); }
  LockGuard(const LockGuard&) = delete;
  LockGuard& operator=(const LockGuard&) = delete;

 private:
  Platform& platform_;
};

}  // namespace prometheus
