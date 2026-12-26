// What a sleeping node needs from the chip, besides the Hal of the core. An interface of its own, so that the always-on
// images neither implement nor carry it. The tests fake it.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"

namespace prometheus {

constexpr size_t kMaxSensors = 8;  // what ESP32-C6 has of pins that can wake it
constexpr size_t kBridgeAddressSize = 6;

// Why the program started.
struct WakeReason {
  uint64_t pins;     // the ones that ended the sleep, as a bit mask of GPIOs. They may have changed back already
  bool after_fault;  // a crash, a watchdog or a supply voltage that was too low, instead of a sleep
};

struct WakePin {
  int gpio;
  bool level;  // the level that ends the sleep. If the pin is there already, the sleep ends at once
};

// What ends the next sleep.
struct SleepPlan {
  static constexpr int64_t kNever = INT64_MAX;

  WakePin pins[kMaxSensors];
  size_t pin_count;
  int64_t wake_at_us;  // in the time of now_us(), or kNever
};

class LowPowerHal {
 public:
  // Goes on through deep sleep, and starts over when the power has been off.
  virtual int64_t now_us() = 0;
  virtual WakeReason wake_reason() = 0;

  // An input that keeps its pull-down, if it has one, and its ability to wake the chip through deep sleep.
  virtual lanot_err_t sensor_input(int gpio, bool pull_down) = 0;
  virtual lanot_err_t sensor_level(int gpio, bool* level) = 0;

  // The calibrated voltage on an analog input.
  virtual lanot_err_t read_millivolts(int gpio, int32_t* millivolts) = 0;

  // ESP-NOW to one receiver, without joining a network. Called at most once for each time the node is awake.
  virtual lanot_err_t radio_start(const uint8_t bridge[kBridgeAddressSize], uint8_t channel) = 0;
  virtual lanot_err_t radio_set_channel(uint8_t channel) = 0;
  // Sends once and waits for the answer. True when the receiver has acknowledged it.
  virtual bool radio_send(const char* data, size_t length) = 0;
  // Keeps what the receiver sends to this chip from now on, for radio_receive(). The radio is receiving anyway while it is
  // on.
  virtual lanot_err_t radio_listen() = 0;
  // Waits for the next message, until `until_us` in the time of now_us(). Returns its length, or 0 when the time is over.
  // One that is longer than `size` is left out. The sender can be forged.
  virtual size_t radio_receive(char* data, size_t size, int64_t until_us) = 0;
  // Unpredictable, with the radio on.
  virtual void random(uint8_t* data, size_t size) = 0;

  // Switches the radio off and sleeps. Memory is lost, except what the caller keeps in RTC memory, and the program starts
  // from the beginning afterwards: on the chip this does not return.
  virtual void deep_sleep(const SleepPlan& plan) = 0;

 protected:
  ~LowPowerHal() = default;
};

}  // namespace prometheus
