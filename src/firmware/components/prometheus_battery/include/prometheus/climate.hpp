// Temperature and humidity for a sleeping node, from the driver that the always-on nodes use.
#pragma once

#include <cstddef>

#include "lanot/lanot_drivers.h"
#include "prometheus/config.hpp"
#include "prometheus/node.hpp"

namespace prometheus {

struct Climate {
  char temperature[LANOT_HDC1080_TEXT_SIZE];  // degrees Celsius
  char humidity[LANOT_HDC1080_TEXT_SIZE];     // percent
};

// The sensor in a section [Hdc1080 <name>] of the configuration. It needs core_init(), for the I2C bus.
class ClimateSensor {
 public:
  ClimateSensor(const DeviceConfig& device, size_t section, const BoardProfile& board)
      : config_(device, section, board) {}
  ClimateSensor(const ClimateSensor&) = delete;
  ClimateSensor& operator=(const ClimateSensor&) = delete;

  // Sets the sensor up and measures, which takes about 20 ms. LANOT_ERR_NO_RESPONSE when it is not connected.
  lanot_err_t read(Climate* out);

 private:
  const ModuleConfig config_;
  Node root_{"Climate"};  // the driver wants to hang its node somewhere
};

}  // namespace prometheus
