// Keeps or gives up an image that was installed over the network: confirm.cpp, and update_esp8266.cpp for that chip.
#pragma once

#include "prometheus/network_server.hpp"

namespace prometheus::ota {

// Whether this image came over the network and has not been confirmed yet. The bootloader goes back to the previous image
// at the next reset unless it is; on ESP8266 start_trial() does that, after a few starts. False for an image flashed over
// USB.
bool image_is_new();

// Returns when the image has been confirmed. Until then it checks once a second whether it can be, so call it last in
// app_main. On ESP8266 it restarts the device when that takes too long.
void confirm_when_working(const NetworkServer& server);

}  // namespace prometheus::ota
