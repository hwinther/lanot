// Decides whether a sleeping node stays awake for an update, and whether a new image is kept. BatteryNode calls it;
// docs/battery-node.md has the whole sequence.
#pragma once

#include <cstdint>

#include "prometheus/battery_config.hpp"
#include "prometheus/low_power_hal.hpp"
#include "prometheus/node_protocol.hpp"
#include "prometheus/update_hal.hpp"

namespace prometheus {

// The part of RetainedState that belongs to NodeUpdater, so all zero after power-on or a reset.
struct UpdateState {
  bool on_trial;
  uint8_t trial_tries;  // attempts to reach the bridge that have failed on trial
  bool attempted;       // attempt_us is valid
  int64_t started_us;   // when the node was last reset
  int64_t attempt_us;   // when the last attempt to update started, or a new image was confirmed
};

class NodeUpdater {
 public:
  // On trial, so many attempts to reach the bridge. With the pauses between them that is about half an hour.
  static constexpr uint8_t kTrialTries = 6;
  // The pause doubles with each failure of the same version, so many times at most: 32 days from one day.
  static constexpr uint8_t kMaxDoublings = 5;
  static constexpr int32_t kUnknownBattery = -1;

  // `node` and what it points to have to live as long as this.
  NodeUpdater(LowPowerHal& radio, UpdateHal& hal, const BatteryConfig& config, const NodeIdentity& node,
              UpdateState& state)
      : radio_(radio), hal_(hal), config_(config), node_(node), state_(state) {}
  NodeUpdater(const NodeUpdater&) = delete;
  NodeUpdater& operator=(const NodeUpdater&) = delete;

  const NodeIdentity& node() const { return node_; }

  // At the first start after a reset.
  void begin(int64_t now);

  // With the radio on, after the rest of a heartbeat. Asks the bridge whether an update waits, if this node has
  // a source for updates and a key. False only when a new image has to be kept from being confirmed: it got no answer.
  bool ask();
  // An attempt to reach the bridge has failed. On trial, the last one goes back to the previous image.
  void unreachable();
  // Carries out what the last answer said, if the rules allow it. On the chip an update that works does not return.
  void update_if_offered(int32_t battery_mv);

 private:
  bool answered(NodeAnswer* answer);
  bool keep_image();
  // Why not to start now, or nullptr. Changes `record` to what has to be stored before the attempt.
  const char* refuse(int32_t battery_mv, UpdateRecord* record) const;

  LowPowerHal& radio_;
  UpdateHal& hal_;
  const BatteryConfig& config_;
  const NodeIdentity& node_;
  UpdateState& state_;
  bool offered_ = false;
  char offered_version_[kVersionSize] = {};
};

}  // namespace prometheus
