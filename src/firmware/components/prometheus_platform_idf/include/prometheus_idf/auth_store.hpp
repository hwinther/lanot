// The key and the counter for signed commands, in NVS.
#pragma once

#include "prometheus/config.hpp"
#include "prometheus/dispatcher.hpp"

namespace prometheus {

// Reads them and tells the dispatcher. Call it after nvs_flash_init(), also when that failed, and before the servers start.
// The device ID is the MAC address of the chip. The option `allow_unsigned` of the configuration opens every command for
// as long as the device has no key.
void start_auth(Dispatcher& dispatcher, const DeviceConfig& config);

// The key on its own, for a device without a dispatcher. False when there is none or it cannot be read.
bool load_device_key(uint8_t (&key)[kDeviceKeySize]);

}  // namespace prometheus
