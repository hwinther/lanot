// LowPowerHal on ESP-IDF, for ESP32-C6. Nothing here has run on a chip.
#pragma once

#include "prometheus/low_power_hal.hpp"

namespace prometheus {

// One instance; the callback of ESP-NOW has no context. Use it from the task that made it.
class IdfLowPowerHal final : public LowPowerHal {
 public:
  IdfLowPowerHal();
  IdfLowPowerHal(const IdfLowPowerHal&) = delete;
  IdfLowPowerHal& operator=(const IdfLowPowerHal&) = delete;

  int64_t now_us() override;
  WakeReason wake_reason() override;

  lanot_err_t sensor_input(int gpio, bool pull_down) override;
  lanot_err_t sensor_level(int gpio, bool* level) override;
  lanot_err_t read_millivolts(int gpio, int32_t* millivolts) override;

  lanot_err_t radio_start(const uint8_t bridge[kBridgeAddressSize], uint8_t channel) override;
  lanot_err_t radio_set_channel(uint8_t channel) override;
  bool radio_send(const char* data, size_t length) override;
  lanot_err_t radio_listen() override;
  size_t radio_receive(char* data, size_t size, int64_t until_us) override;
  void random(uint8_t* data, size_t size) override;

  // Ends ESP-NOW and gives the radio back, for joining a network. No other radio function may be called after it.
  void radio_stop();

  [[noreturn]] void deep_sleep(const SleepPlan& plan) override;

 private:
  uint8_t bridge_[kBridgeAddressSize] = {};
  bool wifi_started_ = false;
};

}  // namespace prometheus
