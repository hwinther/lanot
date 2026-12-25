// What a sleeping node does each time it wakes up: read the pins, send what the bridge has not acknowledged, and decide
// what to wake up for next.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/sensor_logic.h"
#include "prometheus/battery_config.hpp"
#include "prometheus/climate.hpp"
#include "prometheus/low_power_hal.hpp"

namespace prometheus {

// What survives deep sleep. All zero after power-on or a reset. Nothing in here may be a pointer.
struct RetainedState {
  bool initialised;
  bool values_due;       // battery and climate, once per heartbeat
  uint8_t channel;       // the one the bridge last answered on
  uint8_t acked_valid;   // a bit for each sensor: the bridge has acknowledged a state since the last heartbeat
  uint8_t acked_state;   // a bit for each sensor: which one
  uint32_t backoff_s;    // 0 when the last message arrived
  int64_t retry_due_us;  // nothing is sent before this
  int64_t heartbeat_due_us;
  sensor_state_t sensors[kMaxSensors];
};
static_assert(kMaxSensors <= 8, "acked_valid and acked_state have a bit for each sensor");

class BatteryNode {
 public:
  static constexpr int kAttempts = 3;
  static constexpr uint8_t kMaxChannel = 13;
  static constexpr uint32_t kFirstRetryS = 60;

  // Make a new one for each time the chip is awake. `climate` is nullptr without a sensor for it.
  BatteryNode(LowPowerHal& hal, const BatteryConfig& config, RetainedState& state, ClimateSensor* climate = nullptr)
      : hal_(hal), config_(config), state_(state), climate_(climate) {}
  BatteryNode(const BatteryNode&) = delete;
  BatteryNode& operator=(const BatteryNode&) = delete;

  // Call it once. The caller goes to sleep with the answer.
  SleepPlan wake_up();

 private:
  void read_sensors(const WakeReason& reason, bool cold, int64_t now, SleepPlan& plan);
  bool acked(size_t sensor) const;
  bool anything_to_send() const;
  bool send_all();
  bool send(const char* source, const char* value);
  bool send_or_search(const char* message, size_t length);
  bool start_radio();
  void select_antenna();
  void back_off();
  bool battery_text(char* text, size_t size);

  LowPowerHal& hal_;
  const BatteryConfig& config_;
  RetainedState& state_;
  ClimateSensor* const climate_;
  bool radio_on_ = false;
};

}  // namespace prometheus
