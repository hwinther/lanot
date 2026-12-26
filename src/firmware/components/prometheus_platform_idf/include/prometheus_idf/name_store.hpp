// The name that the owner gave the device, in NVS.
#pragma once

#include "prometheus/dispatcher.hpp"

namespace prometheus {

// Reads it and tells the dispatcher. Call it after nvs_flash_init(), also when that failed, and before the servers start.
// `on_change` is for the network, whose host name follows it.
void start_name(Dispatcher& dispatcher, DeviceName::OnChange on_change);

}  // namespace prometheus
