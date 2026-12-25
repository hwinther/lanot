// A room for a sleeping node: pins that change at certain times, a bridge on some channel, and a clock that goes on while
// the node sleeps.
#pragma once

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "prometheus/low_power_hal.hpp"

class FakeLowPowerHal : public prometheus::LowPowerHal {
 public:
  static constexpr int64_t kSecond = 1000000;
  static constexpr int64_t kStartUs = 30000;  // from the end of the sleep until the program runs. Made up

  int64_t clock_us = 300000;  // the first start takes a while
  std::map<int, bool> levels;
  std::multimap<int64_t, std::pair<int, bool>> changes;  // when, and which pin gets which level
  prometheus::WakeReason reason = {};

  bool bridge_on = true;
  bool answers_lost = false;  // the bridge hears the message, the node does not hear the acknowledgement
  int bridge_channel = 1;
  std::vector<int> forbidden_channels;
  std::vector<std::string> received;        // by the bridge
  std::function<void()> while_sending;

  bool radio_broken = false;
  int radio_starts = 0;
  int radio_channel = 0;
  int transmissions = 0;
  std::vector<uint8_t> peer;
  bool radio_was_on_during_measurement = false;

  std::map<int, int32_t> millivolts;
  std::map<int, bool> pull_downs;

  // A pin changes `from_now` seconds later.
  void change(double from_now, int gpio, bool level) {
    changes.insert({clock_us + static_cast<int64_t>(from_now * kSecond), {gpio, level}});
  }

  // Sleeps as planned, and starts the chip again. The next node reads its pins after that.
  void deep_sleep(const prometheus::SleepPlan& plan) override {
    radio_on_ = false;
    reason = {};
    slept_from = clock_us;
    while (true) {
      apply_changes();
      for (size_t i = 0; i < plan.pin_count; ++i) {
        const prometheus::WakePin& pin = plan.pins[i];
        if (levels[pin.gpio] == pin.level) reason.pins |= uint64_t{1} << pin.gpio;
      }
      if (reason.pins != 0 || clock_us >= plan.wake_at_us) {
        clock_us += kStartUs;
        return;
      }
      const int64_t next = changes.empty() ? plan.wake_at_us : std::min(plan.wake_at_us, changes.begin()->first);
      if (next == prometheus::SleepPlan::kNever) return;
      clock_us = next;
    }
  }
  int64_t slept_from = 0;

  int64_t now_us() override { return clock_us; }
  prometheus::WakeReason wake_reason() override { return reason; }

  lanot_err_t sensor_input(int gpio, bool pull_down) override {
    pull_downs[gpio] = pull_down;
    return LANOT_OK;
  }
  lanot_err_t sensor_level(int gpio, bool* level) override {
    apply_changes();
    *level = levels[gpio];
    return LANOT_OK;
  }
  lanot_err_t read_millivolts(int gpio, int32_t* value) override {
    if (radio_on_) radio_was_on_during_measurement = true;
    if (millivolts.count(gpio) == 0) return LANOT_FAIL;
    *value = millivolts[gpio];
    return LANOT_OK;
  }

  lanot_err_t radio_start(const uint8_t bridge[prometheus::kBridgeAddressSize], uint8_t channel) override {
    ++radio_starts;
    if (radio_broken) return LANOT_FAIL;
    peer.assign(bridge, bridge + prometheus::kBridgeAddressSize);
    radio_channel = channel;
    radio_on_ = true;
    return LANOT_OK;
  }
  lanot_err_t radio_set_channel(uint8_t channel) override {
    if (std::count(forbidden_channels.begin(), forbidden_channels.end(), channel) != 0) return LANOT_ERR_INVALID_ARG;
    radio_channel = channel;
    return LANOT_OK;
  }
  bool radio_send(const char* data, size_t length) override {
    ++transmissions;
    clock_us += 5000;
    if (while_sending) while_sending();
    if (!radio_on_ || !bridge_on || radio_channel != bridge_channel) return false;
    received.emplace_back(data, length);
    return !answers_lost;
  }

 private:
  void apply_changes() {
    while (!changes.empty() && changes.begin()->first <= clock_us) {
      levels[changes.begin()->second.first] = changes.begin()->second.second;
      changes.erase(changes.begin());
    }
  }

  bool radio_on_ = false;
};
