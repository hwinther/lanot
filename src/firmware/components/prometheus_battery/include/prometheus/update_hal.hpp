// What a sleeping node needs to update itself, besides LowPowerHal. Only used after the bridge has said that an update
// waits, and while a new image is on trial. The tests fake it.
#pragma once

#include <cstdint>

#include "prometheus/auth.hpp"
#include "prometheus/node_protocol.hpp"

namespace prometheus {

// Survives a reset and a flat battery. Written before an attempt starts, so an attempt that ends in a power cut counts.
struct UpdateRecord {
  static constexpr uint8_t kFormat = 1;
  uint8_t format;
  uint8_t attempts;  // in a row to install `version`, without a confirmed image at the end. 0: nothing to remember
  char version[kVersionSize];
};
static_assert(sizeof(UpdateRecord) == 35, "it is stored");

class UpdateHal {
 public:
  // Whether install() refuses an image that is not signed.
  virtual bool checks_signatures() = 0;
  // False without a key. It is the one for signed commands.
  virtual bool load_key(uint8_t (&key)[kDeviceKeySize]) = 0;

  // Without a record, or with one that cannot be read: all zero. Saving is complete or has not happened.
  virtual void load_record(UpdateRecord* record) = 0;
  virtual bool save_record(const UpdateRecord& record) = 0;

  // The running image was installed over the network and is not confirmed. A reset now goes back to the previous one, and
  // a deep sleep does not.
  virtual bool on_trial() = 0;
  virtual bool confirm() = 0;
  // Gives up the running image and restarts with the previous one: returns only when there is none.
  virtual void go_back() = 0;

  // Leaves ESP-NOW and joins the network whose name and password are stored. Returns why it did not work, or nullptr.
  // The radio can only be switched off after this.
  virtual const char* join_network() = 0;
  // Fetches, checks and installs the image of the source, and restarts into it. Returns only when that did not work, with
  // the reason, and the running image is the one to start next. Both calls end by themselves after a limited time.
  virtual const char* install(const char* url) = 0;

 protected:
  ~UpdateHal() = default;
};

}  // namespace prometheus
