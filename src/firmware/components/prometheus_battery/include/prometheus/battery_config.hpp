// The configuration of a sleeping node, checked. The text format is the one of DeviceConfig and BoardProfile; the README of
// this component has the keys.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"
#include "lanot/sensor_logic.h"
#include "prometheus/config.hpp"
#include "prometheus/low_power_hal.hpp"

namespace prometheus {

constexpr int kNoPin = -1;

// Which GPIOs can do what, as bit masks.
struct ChipPins {
  uint64_t wake;    // can end a deep sleep
  uint64_t analog;  // can be measured
};
constexpr ChipPins kEsp32C6Pins = {0xff, 0x7f};

struct SensorConfig {
  const char* source;     // the middle part of the message
  const char* on_state;   // the last part, when the state is on
  const char* off_state;  // and when it is off
  sensor_kind_t kind;
  int gpio;
  int64_t hold_us;  // SENSOR_MOTION
};

// The texts are those of the DeviceConfig, which has to live as long as this.
struct BatteryConfig {
  const char* room;
  uint8_t bridge[kBridgeAddressSize];
  uint8_t channel;  // the first one to try
  uint32_t heartbeat_s;
  uint32_t awake_ms;  // how long to stay awake before each sleep, to have time to read the log. 0 in normal use
  bool pull_down;     // the ones in the chip

  SensorConfig sensors[kMaxSensors];
  size_t sensor_count;

  const char* battery_source;
  int battery_gpio;  // kNoPin when the battery is not measured
  int32_t battery_divider_permille;

  int climate_section;  // where [Hdc1080 ...] is in the DeviceConfig, or -1
  int sda;
  int scl;

  // Both low for the antenna on the board. kNoPin on a board that has no switch.
  int antenna_enable;
  int antenna_select;
};

struct BatteryConfigError {
  char message[112];
};

// Everything that cannot work is an error, since a sleeping node cannot be asked what is wrong with it. On an error *out
// is not to be used.
lanot_err_t load_battery_config(const DeviceConfig& device, const BoardProfile& board, const ChipPins& chip,
                                BatteryConfig* out, BatteryConfigError* error);

}  // namespace prometheus
