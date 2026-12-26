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
  // What the bridge sends back for a message, and how many microseconds after it was sent
  std::function<std::vector<std::pair<int64_t, std::string>>(const std::string&)> answer;
  // Or a real bridge: it gets every message at once, and sends with to_node()
  std::function<void(const std::string&)> heard;
  int64_t listened_us = 0;  // in radio_receive()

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
    listening_ = false;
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
    if (answer && listening_) {
      for (const auto& [after, text] : answer(received.back())) on_the_way.insert({clock_us + after, text});
    }
    if (heard) heard(received.back());
    return !answers_lost;
  }
  // False when the node does not listen: then its radio does not acknowledge the message either.
  bool to_node(const std::string& text, int64_t after_us) {
    if (!radio_on_ || !listening_ || radio_channel != bridge_channel) return false;
    on_the_way.insert({clock_us + after_us, text});
    return true;
  }

  std::multimap<int64_t, std::string> on_the_way;

  lanot_err_t radio_listen() override {
    if (!radio_on_) return LANOT_ERR_INVALID_STATE;
    listening_ = true;
    on_the_way.clear();
    return LANOT_OK;
  }
  size_t radio_receive(char* data, size_t size, int64_t until_us) override {
    const int64_t start = clock_us;
    std::string text;
    while (text.empty() && !on_the_way.empty() && on_the_way.begin()->first < until_us) {
      clock_us = std::max(clock_us, on_the_way.begin()->first);
      if (on_the_way.begin()->second.size() <= size) text = on_the_way.begin()->second;
      on_the_way.erase(on_the_way.begin());
    }
    if (text.empty()) clock_us = std::max(clock_us, until_us);
    listened_us += clock_us - start;
    text.copy(data, text.size());
    return text.size();
  }
  void random(uint8_t* data, size_t size) override {
    random_with_radio_off |= !radio_on_;
    for (size_t i = 0; i < size; ++i) data[i] = static_cast<uint8_t>(++random_ * 167 >> 3);
  }
  bool random_with_radio_off = false;

  // Without a sleep: what was on is off, and the clock goes on, as it may do on the chip.
  void reset(bool fault) {
    radio_on_ = false;
    listening_ = false;
    reason = {0, fault};
    clock_us += 300000;
  }

 private:
  void apply_changes() {
    while (!changes.empty() && changes.begin()->first <= clock_us) {
      levels[changes.begin()->second.first] = changes.begin()->second.second;
      changes.erase(changes.begin());
    }
  }

  bool radio_on_ = false;
  bool listening_ = false;
  unsigned random_ = 0;
};
