#include "prometheus/node_updater.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace prometheus {

namespace {

constexpr int64_t kUsPerMs = 1000;
constexpr int64_t kUsPerS = 1000000;

void log_two(lanot_log_level_t level, const char* text, const char* detail) {
  char message[160];
  snprintf(message, sizeof message, "%s%s", text, detail);
  lanot_log(level, message);
}

}  // namespace

void NodeUpdater::begin(int64_t now) {
  state_ = {};
  state_.started_us = now;
  state_.on_trial = hal_.on_trial();
  if (state_.on_trial) lanot_log(LANOT_LOG_WARN, "new image: it is kept when the bridge has answered it");
}

bool NodeUpdater::ask() {
  NodeAnswer answer = {};
  offered_ = false;
  if (!answered(&answer)) return !state_.on_trial;
  if (state_.on_trial && !keep_image()) return false;
  offered_ = answer.update;
  memcpy(offered_version_, answer.version, sizeof offered_version_);
  return true;
}

bool NodeUpdater::answered(NodeAnswer* answer) {
  if (config_.update_url == nullptr) return false;
  // Nobody can get at this node to repair it, so TLS alone is not enough unless the owner says so
  if (!hal_.checks_signatures() && !config_.allow_unsigned_images) {
    lanot_log(LANOT_LOG_WARN, "no updates: this firmware has no public key, and allow_unsigned_images is off");
    return false;
  }
  uint8_t key[kDeviceKeySize];
  if (!hal_.load_key(key)) {
    lanot_log(LANOT_LOG_WARN, "no updates: the node has no key");
    return false;
  }

  uint8_t random[kNonceSize];
  radio_.random(random, sizeof random);
  NodeNonce nonce;
  nonce.set(random);
  char message[kMaxNodeMessage + 1];
  const size_t length = write_question(key, node_, config_.room, nonce, message);
  if (length == 0) return false;

  // From before the question on: the answer can be there before the acknowledgement has been noticed
  if (radio_.radio_listen() != LANOT_OK || !radio_.radio_send(message, length)) return false;
  // Whatever else is received does not make the window longer
  const int64_t until = radio_.now_us() + config_.listen_ms * kUsPerMs;
  while (const size_t received = radio_.radio_receive(message, kMaxNodeMessage, until)) {
    if (read_answer(key, node_, nonce, message, received, answer)) return true;
    lanot_log(LANOT_LOG_WARN, "ignored a message that is not an answer from the bridge");
  }
  lanot_log(LANOT_LOG_INFO, "the bridge does not answer questions");
  return false;
}

bool NodeUpdater::keep_image() {
  if (!hal_.confirm()) {
    lanot_log(LANOT_LOG_ERROR, "cannot confirm the new image");
    return false;
  }
  lanot_log(LANOT_LOG_INFO, "the new image is confirmed");
  state_.on_trial = false;
  state_.attempted = true;
  state_.attempt_us = radio_.now_us();
  // If the power goes before this, the record has the version of the running image, and refuse() ignores it
  hal_.save_record({});
  return true;
}

void NodeUpdater::unreachable() {
  if (!state_.on_trial || ++state_.trial_tries < kTrialTries) return;
  lanot_log(LANOT_LOG_ERROR, "the new image gets no answer from the bridge, going back to the previous one");
  hal_.go_back();
  lanot_log(LANOT_LOG_ERROR, "there is no previous image");
  state_.on_trial = false;
}

const char* NodeUpdater::refuse(int32_t battery_mv, UpdateRecord* record) const {
  char running[kVersionSize];
  copy_word(node_.version, running, sizeof running);
  if (strcmp(offered_version_, running) == 0) return "it is the running version";
  if (config_.min_battery_mv > 0 && battery_mv < config_.min_battery_mv) return "the battery is too low";

  if (record->format != UpdateRecord::kFormat) *record = {};
  record->version[sizeof record->version - 1] = '\0';
  if (strcmp(record->version, running) == 0) *record = {};  // it was installed, and worked

  const bool again = record->attempts > 0 && strcmp(record->version, offered_version_) == 0;
  // How long ago an attempt before the last reset was is not known, so the pause starts at the reset
  if (state_.attempted || record->attempts > 0) {
    const int doublings = again ? std::min<int>(record->attempts - 1, kMaxDoublings) : 0;
    const int64_t pause = (config_.update_pause_s * kUsPerS) << doublings;
    if (radio_.now_us() - (state_.attempted ? state_.attempt_us : state_.started_us) < pause) {
      return "too soon after the last attempt";
    }
  }
  record->format = UpdateRecord::kFormat;
  record->attempts = static_cast<uint8_t>(again ? std::min(record->attempts + 1, 255) : 1);
  memcpy(record->version, offered_version_, sizeof record->version);
  return nullptr;
}

void NodeUpdater::update_if_offered(int32_t battery_mv) {
  if (!offered_) return;
  offered_ = false;
  UpdateRecord record = {};
  hal_.load_record(&record);
  const char* reason = refuse(battery_mv, &record);
  // Counted before it starts. An attempt that cannot be counted could be repeated for ever
  if (reason == nullptr && !hal_.save_record(record)) reason = "the attempt cannot be stored";
  if (reason != nullptr) {
    log_two(LANOT_LOG_WARN, "an update waits, but not now: ", reason);
    return;
  }
  state_.attempted = true;
  state_.attempt_us = radio_.now_us();
  log_two(LANOT_LOG_INFO, "staying awake to update to ", offered_version_);
  reason = hal_.join_network();
  if (reason == nullptr) reason = hal_.install(config_.update_url);
  if (reason != nullptr) log_two(LANOT_LOG_ERROR, "no update: ", reason);
}

}  // namespace prometheus
