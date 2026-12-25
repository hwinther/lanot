// UpdateHal on ESP-IDF, for ESP32-C6, and what a node keeps in NVS. Nothing here has run on a chip.
//
// In NVS, all written over USB with tools/node_nvs.py until there is a setup mode:
//   lanot_net/station   name and password of the WiFi network, as prometheus_net stores them
//   lanot_auth/key      the device key, as signed commands have it
//   lanot_node/conf     the configuration, for an image that has none of its own
//   lanot_node/update   the UpdateRecord, written by the node itself
#pragma once

#include <cstddef>

#include "esp_err.h"
#include "prometheus/low_power_idf.hpp"
#include "prometheus/update_hal.hpp"

namespace prometheus {

// Calling it again does nothing. NVS that cannot be used is erased, since a node has to go on reporting, except by an
// image on trial: that goes back to the previous one, which could read it.
esp_err_t start_node_storage();

// The stored configuration, or an empty text.
void load_stored_config(char* text, size_t size);

// Returns only when there is no previous image.
void go_back_to_previous_image();
bool image_on_trial();

class IdfUpdateHal final : public UpdateHal {
 public:
  // `built_in_config` is stored before an update, so that the next image can be one without a configuration. nullptr when
  // the running image uses the stored one.
  IdfUpdateHal(IdfLowPowerHal& radio, const char* built_in_config) : radio_(radio), config_(built_in_config) {}
  IdfUpdateHal(const IdfUpdateHal&) = delete;
  IdfUpdateHal& operator=(const IdfUpdateHal&) = delete;

  bool checks_signatures() override;
  bool load_key(uint8_t (&key)[kDeviceKeySize]) override;
  void load_record(UpdateRecord* record) override;
  bool save_record(const UpdateRecord& record) override;
  bool on_trial() override { return image_on_trial(); }
  bool confirm() override;
  void go_back() override { go_back_to_previous_image(); }
  const char* join_network() override;
  const char* install(const char* url) override;

 private:
  IdfLowPowerHal& radio_;
  const char* const config_;
};

}  // namespace prometheus
