// Going back to the previous image without the bootloader: prometheus_ota/trial.hpp.
#include <cstring>
#include <initializer_list>

#include "check.hpp"
#include "prometheus_ota/trial.hpp"

namespace {

using namespace prometheus::ota;

constexpr uint32_t kOld = 0x10000;
constexpr uint32_t kNew = 0x110000;

void test_crash_loop() {
  TrialRecord stored = new_trial(kNew, "v2", "v1");
  for (int start = 1; start <= kTrialStarts; ++start) {
    CHECK(next_step(stored, kNew, "v2") == TrialStep::kTrial);
    CHECK_EQ(stored.starts, static_cast<uint8_t>(start));
  }
  CHECK(next_step(stored, kNew, "v2") == TrialStep::kGoBack);
  // the power goes before the other slot has been chosen
  CHECK(next_step(stored, kNew, "v2") == TrialStep::kGoBack);
  const TrialRecord before = stored;
  for (int i = 0; i < 3; ++i) CHECK(next_step(stored, kOld, "v1") == TrialStep::kUndone);
  CHECK(memcmp(&before, &stored, sizeof stored) == 0);  // nothing to write at every start after that
}

void test_other_starts() {
  // the power goes between the record and the choice of the slot, or the bootloader refuses the new image
  TrialRecord record = new_trial(kNew, "v2", "v1");
  CHECK(next_step(record, kOld, "v1") == TrialStep::kUndone);
  // flashed over USB meanwhile, in either slot
  CHECK(next_step(record, kOld, "v3") == TrialStep::kForget);
  CHECK(next_step(record, kNew, "v3") == TrialStep::kForget);
  CHECK(next_step(record, kNew, "v1") == TrialStep::kForget);
  // from a firmware that stores something else
  record.format = 9;
  CHECK(next_step(record, kNew, "v2") == TrialStep::kForget);
  // as long as the version in an image can be
  const char longest[] = "v0.2.5-60-g17f5219-dirty-1234567";
  static_assert(sizeof longest == 33, "one more than is stored");
  record = new_trial(kNew, longest, longest);
  CHECK_EQ(record.version[31], '\0');
  CHECK(next_step(record, kNew, longest) == TrialStep::kTrial);
}

lanot_net_status_t network(lanot_net_mode_t mode, lanot_net_error_t error = LANOT_NET_ERROR_NONE) {
  lanot_net_status_t status = {};
  status.mode = mode;
  status.error = error;
  strcpy(status.ssid, "home");
  return status;
}

using Verdict = TrialWatch::Verdict;

void test_watch() {
  const lanot_net_status_t up = network(LANOT_NET_CONNECTED);
  const lanot_net_status_t down = network(LANOT_NET_CONNECTING, LANOT_NET_ERROR_AUTH);
  const char* reason = nullptr;
  {
    TrialWatch watch;
    for (uint32_t t = 5; t < 65; ++t) CHECK(watch.update(up, true, t, reason) == Verdict::kWait);
    CHECK(reason == nullptr);
    CHECK(watch.update(up, true, 65, reason) == Verdict::kKeep);
    CHECK(reason != nullptr);
  }
  {  // the minute starts again when the connection goes, or the servers
    TrialWatch watch;
    CHECK(watch.update(up, true, 5, reason) == Verdict::kWait);
    CHECK(watch.update(down, true, 50, reason) == Verdict::kWait);
    CHECK(watch.update(up, true, 51, reason) == Verdict::kWait);
    CHECK(watch.update(up, true, 110, reason) == Verdict::kWait);
    CHECK(watch.update(up, false, 111, reason) == Verdict::kWait);
    CHECK(watch.update(up, true, 112, reason) == Verdict::kWait);
    CHECK(watch.update(up, true, 172, reason) == Verdict::kKeep);
  }
  {  // it never gets there
    TrialWatch watch;
    CHECK(watch.update(down, true, 899, reason) == Verdict::kWait);
    CHECK(watch.update(down, true, 900, reason) == Verdict::kRestart);
  }
  {  // connected just before the end
    TrialWatch watch;
    CHECK(watch.update(up, true, 890, reason) == Verdict::kWait);
    CHECK(watch.update(up, true, 900, reason) == Verdict::kWait);
    CHECK(watch.update(up, true, 950, reason) == Verdict::kKeep);
  }
  {  // an access point that is off does not undo the update
    TrialWatch watch;
    lanot_net_status_t off = network(LANOT_NET_SETUP, LANOT_NET_ERROR_NOT_FOUND);
    off.setup_open = true;
    strcpy(off.ip, "192.168.4.1");
    Verdict verdict = Verdict::kWait;
    uint32_t t = 1;
    for (; verdict == Verdict::kWait; ++t) verdict = watch.update(off, true, t, reason);
    CHECK(verdict == Verdict::kKeep);
    CHECK_EQ(t, ImageCheck::kFallbackSeconds + TrialWatch::kKeepAfterSeconds + 1);
  }
}

}  // namespace

int main() {
  test_crash_loop();
  test_other_starts();
  test_watch();
  return check::report();
}
