// The bridge on the chip: ESP-NOW beside the WiFi connection, the task that answers, and NVS. For ESP-IDF only.
#pragma once

#include "lanot/lanot_core.h"

namespace prometheus {

// Registers the module "NodeBridge" with what it needs from the chip. Call it before the configuration is loaded.
// `settled` tells whether the running image is confirmed; it is asked before a node is told to update.
lanot_err_t register_idf_bridge(bool (*settled)());

// Reads the keys and starts the task, if the configuration has the module. Call it after nvs_flash_init(), and before the
// network starts.
lanot_err_t start_bridge_task();

// Call it whenever the device has joined a network or opened its own. ESP-NOW starts then, and again after the radio was off.
// Returns at once, and does nothing without the module.
void bridge_radio_started();

}  // namespace prometheus
