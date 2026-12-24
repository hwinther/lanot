// Keeps or gives up an image that was installed over the network. ESP-IDF only.
#pragma once

#include "prometheus/network_server.hpp"

namespace prometheus::ota {

// Whether this image was started for the first time after OTA. The bootloader goes back to the previous image at the
// next reset unless it is confirmed. False for an image flashed over USB.
bool image_is_new();

// Returns when the image has been confirmed. Until then it checks once a second whether it can be, so call it last in
// app_main.
void confirm_when_working(const NetworkServer& server);

}  // namespace prometheus::ota
