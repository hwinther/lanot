#include "prometheus/battery_node.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace prometheus {

namespace {

constexpr int64_t kUsPerS = 1000000;
// Two names of kMaxName and a value, with underscores between. ESP-NOW takes 250 bytes.
constexpr size_t kMaxMessage = 2 * kMaxName + kVersionSize;
static_assert(kVersionSize >= LANOT_HDC1080_TEXT_SIZE, "the longest value is a version");

__attribute__((format(printf, 2, 3))) void log_line(lanot_log_level_t level, const char* format, ...) {
  char message[kMaxMessage + 48];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(message, sizeof message, format, arguments);
  va_end(arguments);
  lanot_log(level, message);
}

}  // namespace

SleepPlan BatteryNode::wake_up() {
  const int64_t now = hal_.now_us();
  const WakeReason reason = hal_.wake_reason();
  const bool cold = !state_.initialised;  // power-on or reset, not the end of a sleep
  if (cold) {
    state_ = {};
    state_.initialised = true;
    state_.channel = config_.channel;
    if (updater_ != nullptr) updater_->begin(now);
    // The radio is what an empty battery cannot feed. Without a pause it would go from reset to reset until it is flat.
    if (reason.after_fault) {
      log_line(LANOT_LOG_WARN, "restarted after a fault, waiting before the radio is used");
      back_off();
    }
  }
  if (cold || now >= state_.heartbeat_due_us) {
    // Everything counts as not reported, so that it stays due until it has arrived
    state_.heartbeat_due_us = now + config_.heartbeat_s * kUsPerS;
    state_.acked_valid = 0;
    state_.values_due = true;
  }

  // The pins are armed for the levels they have now, before anything is sent. One that changes while the radio is on is
  // then already at its wake level when the chip goes to sleep, and wakes it again at once.
  SleepPlan plan = {};
  read_sensors(reason, cold, now, plan);

  bool pending = anything_to_send();
  if (pending && now >= state_.retry_due_us) {
    if (send_all()) {
      state_.backoff_s = 0;
      state_.retry_due_us = 0;
      pending = false;
    } else {
      back_off();
      if (updater_ != nullptr) updater_->unreachable();
    }
  }

  // What is pending goes out together with the heartbeat, should that become due first: retry_due_us is never more than
  // one heartbeat away, and waking up only to find that nothing may be sent yet costs energy.
  plan.wake_at_us = pending ? state_.retry_due_us : state_.heartbeat_due_us;
  for (size_t i = 0; i < config_.sensor_count; ++i) {
    const int64_t deadline = state_.sensors[i].deadline_us;
    if (deadline != 0) plan.wake_at_us = std::min(plan.wake_at_us, deadline);
  }
  // Last, with everything reported and ready for sleep: a pin that changes meanwhile ends the sleep at once
  if (updater_ != nullptr) updater_->update_if_offered(battery_mv_);
  return plan;
}

void BatteryNode::read_sensors(const WakeReason& reason, bool cold, int64_t now, SleepPlan& plan) {
  for (size_t i = 0; i < config_.sensor_count; ++i) {
    const SensorConfig& sensor = config_.sensors[i];
    bool level = false;
    lanot_err_t error = hal_.sensor_input(sensor.gpio, config_.pull_down);
    if (error == LANOT_OK) error = hal_.sensor_level(sensor.gpio, &level);
    if (error != LANOT_OK) log_line(LANOT_LOG_ERROR, "%s: cannot read GPIO %d", sensor.source, sensor.gpio);

    if (cold) sensor_reset(&state_.sensors[i], level);
    const bool woke = (reason.pins >> sensor.gpio & 1) != 0;
    const arm_t arm = sensor_update(sensor.kind, &state_.sensors[i], level, woke, now, sensor.hold_us);
    if (arm != ARM_NONE) plan.pins[plan.pin_count++] = {sensor.gpio, arm == ARM_HIGH};
    log_line(LANOT_LOG_INFO, "%s: pin %d%s, state %s", sensor.source, level ? 1 : 0, woke ? " woke the chip" : "",
        state_.sensors[i].state ? sensor.on_state : sensor.off_state);
  }
}

bool BatteryNode::acked(size_t sensor) const {
  const bool valid = (state_.acked_valid >> sensor & 1) != 0;
  return valid && ((state_.acked_state >> sensor & 1) != 0) == state_.sensors[sensor].state;
}

bool BatteryNode::anything_to_send() const {
  if (state_.values_due) return true;
  for (size_t i = 0; i < config_.sensor_count; ++i) {
    if (!acked(i)) return true;
  }
  return false;
}

// False as soon as one message does not arrive: the others would not either, and trying costs a lot.
bool BatteryNode::send_all() {
  // Measured before the radio starts. It pulls the voltage down, and would be on for nothing meanwhile.
  Climate climate = {};
  if (state_.values_due) measure_battery();
  bool has_climate = false;
  if (state_.values_due && climate_ != nullptr) {
    const lanot_err_t error = climate_->read(&climate);
    has_climate = error == LANOT_OK;
    if (!has_climate) log_line(LANOT_LOG_WARN, "no answer from the HDC1080: error 0x%x", static_cast<unsigned>(error));
  }

  for (size_t i = 0; i < config_.sensor_count; ++i) {
    if (acked(i)) continue;
    const SensorConfig& sensor = config_.sensors[i];
    const uint8_t bit = static_cast<uint8_t>(1u << i);
    const bool state = state_.sensors[i].state;
    if (!send(sensor.source, state ? sensor.on_state : sensor.off_state)) {
      // It may have arrived, with only the answer lost. So neither state counts as known from here on
      state_.acked_valid = static_cast<uint8_t>(state_.acked_valid & ~bit);
      return false;
    }
    state_.acked_valid = static_cast<uint8_t>(state_.acked_valid | bit);
    state_.acked_state = static_cast<uint8_t>(state ? state_.acked_state | bit : state_.acked_state & ~bit);
  }
  if (battery_mv_ >= 0) {
    char battery[12];
    snprintf(battery, sizeof battery, "%" PRId32, battery_mv_);
    if (!send(config_.battery_source, battery)) return false;
  }
  if (has_climate && (!send("temperature", climate.temperature) || !send("humidity", climate.humidity))) return false;
  if (state_.values_due && updater_ != nullptr) {
    char version[kVersionSize];
    copy_word(updater_->node().version, version, sizeof version);
    if (!send(kFirmwareSource, version) || !updater_->ask()) return false;
  }
  state_.values_due = false;
  return true;
}

void BatteryNode::measure_battery() {
  if (config_.battery_gpio == kNoPin) return;
  int32_t millivolts = 0;
  const lanot_err_t error = hal_.read_millivolts(config_.battery_gpio, &millivolts);
  if (error != LANOT_OK || millivolts < 0) {
    log_line(LANOT_LOG_WARN, "cannot measure the battery: error 0x%x", static_cast<unsigned>(error));
    return;
  }
  battery_mv_ = static_cast<int32_t>(int64_t{millivolts} * config_.battery_divider_permille / 1000);
}

bool BatteryNode::send(const char* source, const char* value) {
  char message[kMaxMessage];
  const int length = snprintf(message, sizeof message, "%s_%s_%s", config_.room, source, value);
  if (length < 0 || static_cast<size_t>(length) >= sizeof message) return false;
  if (!start_radio()) return false;
  if (send_or_search(message, static_cast<size_t>(length))) {
    log_line(LANOT_LOG_INFO, "sent %s on channel %d", message, state_.channel);
    return true;
  }
  log_line(LANOT_LOG_WARN, "no answer from the bridge to %s", message);
  return false;
}

// The bridge is on the channel of its access point, which can change. When the one that worked last does not answer, the
// others are tried, and the one that works is remembered.
bool BatteryNode::send_or_search(const char* message, size_t length) {
  for (int i = 0; i < kAttempts; ++i) {
    if (hal_.radio_send(message, length)) return true;
  }
  for (uint8_t channel = 1; channel <= kMaxChannel; ++channel) {
    // Not every channel is allowed everywhere
    if (channel == state_.channel || hal_.radio_set_channel(channel) != LANOT_OK) continue;
    if (hal_.radio_send(message, length)) {
      state_.channel = channel;
      return true;
    }
  }
  return false;
}

bool BatteryNode::start_radio() {
  if (radio_on_) return true;
  select_antenna();
  const lanot_err_t error = hal_.radio_start(config_.bridge, state_.channel);
  if (error != LANOT_OK) log_line(LANOT_LOG_ERROR, "the radio does not start: error 0x%x", static_cast<unsigned>(error));
  radio_on_ = error == LANOT_OK;
  return radio_on_;
}

void BatteryNode::select_antenna() {
  if (config_.antenna_enable == kNoPin) return;
  for (const int gpio : {config_.antenna_enable, config_.antenna_select}) {
    lanot_err_t error = lanot_gpio_mode(gpio, LANOT_GPIO_OUTPUT);
    if (error == LANOT_OK) error = lanot_gpio_write(gpio, false);
    if (error != LANOT_OK) log_line(LANOT_LOG_ERROR, "cannot switch the antenna with GPIO %d", gpio);
  }
}

// So that a bridge without power does not empty the battery.
void BatteryNode::back_off() {
  const uint32_t next = state_.backoff_s != 0 ? state_.backoff_s * 2 : kFirstRetryS;
  state_.backoff_s = std::min(next, config_.heartbeat_s);
  state_.retry_due_us = hal_.now_us() + state_.backoff_s * kUsPerS;
}

}  // namespace prometheus
