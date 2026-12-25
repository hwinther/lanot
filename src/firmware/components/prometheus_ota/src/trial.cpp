#include "prometheus_ota/trial.hpp"

#include <cstring>

namespace prometheus::ota {

namespace {

bool same(const char (&stored)[32], const char* version) {
  char text[32] = {};
  strncpy(text, version, sizeof text - 1);
  return memcmp(stored, text, sizeof text) == 0;
}

}  // namespace

TrialRecord new_trial(uint32_t slot, const char* version, const char* previous) {
  TrialRecord record = {};
  record.format = TrialRecord::kFormat;
  record.slot = slot;
  strncpy(record.version, version, sizeof record.version - 1);
  strncpy(record.previous, previous, sizeof record.previous - 1);
  return record;
}

TrialStep next_step(TrialRecord& record, uint32_t running_slot, const char* running_version) {
  if (record.format != TrialRecord::kFormat) return TrialStep::kForget;
  if (record.slot == running_slot && same(record.version, running_version)) {
    if (record.going_back != 0 || record.starts >= kTrialStarts) {
      record.going_back = 1;
      return TrialStep::kGoBack;
    }
    ++record.starts;
    return TrialStep::kTrial;
  }
  return record.slot != running_slot && same(record.previous, running_version) ? TrialStep::kUndone : TrialStep::kForget;
}

TrialWatch::Verdict TrialWatch::update(const lanot_net_status_t& status, bool serving, uint32_t uptime_seconds,
                                       const char*& reason) {
  const char* works = check_.update(status, serving, uptime_seconds);
  if (works == nullptr) {
    working_ = false;
    return uptime_seconds >= kRestartAfterSeconds ? Verdict::kRestart : Verdict::kWait;
  }
  if (!working_) {
    working_ = true;
    since_ = uptime_seconds;
  }
  if (uptime_seconds - since_ < kKeepAfterSeconds) return Verdict::kWait;
  reason = works;
  return Verdict::kKeep;
}

}  // namespace prometheus::ota
