// Going back to the previous image without help from the bootloader. No platform dependencies.
//
// The record is written before a new image is started for the first time, and removed when it has proved itself. While it is
// there, each start of the new image is counted, before the image does anything else.
#pragma once

#include <cstdint>

#include "prometheus_ota/image_check.hpp"

namespace prometheus::ota {

// Stored as it is, so a change needs a new kFormat.
struct TrialRecord {
  static constexpr uint8_t kFormat = 1;
  uint8_t format;
  uint8_t starts;      // of the new image so far
  uint8_t going_back;  // 1: it is given up, only the other slot is wanted
  uint8_t zero;
  uint32_t slot;      // where the new image is
  char version[32];   // of the new image
  char previous[32];  // of the image that installed it
};
static_assert(sizeof(TrialRecord) == 72, "it is stored");

TrialRecord new_trial(uint32_t slot, const char* version, const char* previous);

enum class TrialStep {
  kTrial,   // store the changed record, and go on. If it cannot be stored, go back, as nothing would end a crash loop
  kGoBack,  // store the changed record, and start the other slot
  kUndone,  // the previous image runs again. Nothing to store
  kForget,  // the record is about neither, for example after flashing over USB: remove it
};
// The new image gets this many starts; the one after that goes back. More than one, so that a power cut does not undo an
// update.
constexpr uint8_t kTrialStarts = 3;

// What to do at startup when there is a record.
TrialStep next_step(TrialRecord& record, uint32_t running_slot, const char* running_version);

// While a new image runs. ImageCheck decides when it works; that has to stay true for a while.
class TrialWatch {
 public:
  static constexpr uint32_t kKeepAfterSeconds = 60;
  // Longer than ImageCheck::kFallbackSeconds and the 60 seconds, so that an access point that is off does not count
  // against the image
  static constexpr uint32_t kRestartAfterSeconds = 900;

  enum class Verdict { kWait, kKeep, kRestart };
  // Call it about once a second. `reason` is set with kKeep. kRestart uses up one of the starts, so that an image without
  // a network goes back without anyone at the device.
  Verdict update(const lanot_net_status_t& status, bool serving, uint32_t uptime_seconds, const char*& reason);

 private:
  ImageCheck check_;
  bool working_ = false;
  uint32_t since_ = 0;
};

}  // namespace prometheus::ota
