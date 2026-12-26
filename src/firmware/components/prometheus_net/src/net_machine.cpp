#include "net_machine.hpp"

namespace prometheus::net {

void Machine::start(const Credentials* stored, int64_t now) {
  has_stored_ = stored != nullptr;
  if (!has_stored_) {
    show_setup(false, now);
    return;
  }
  stored_ = *stored;
  attempt(now);
}

lanot_net_mode_t Machine::mode() const {
  if (station_ == Station::kConnected) return LANOT_NET_CONNECTED;
  if (trial_) return LANOT_NET_CONNECTING;
  if (setup_) return LANOT_NET_SETUP;
  return station_ == Station::kIdle ? LANOT_NET_OFF : LANOT_NET_CONNECTING;
}

// --- Station ---

void Machine::attempt(int64_t now) {
  station_ = Station::kConnecting;
  step_at_ = now + kConnectTimeout;
  update_radio();
  if (!radio_.connect(*active())) failed(LANOT_NET_ERROR_OTHER, now);
}

void Machine::wait(int64_t delay, int64_t now) {
  station_ = Station::kWaiting;
  step_at_ = now + delay;
  update_radio();
}

void Machine::failed(lanot_net_error_t error, int64_t now) {
  error_ = error;
  ++failures_;
  if (trial_) {
    if (failures_ < kTrialAttempts) {
      wait(kFirstRetry, now);
      return;
    }
    trial_ = false;
    candidate_ = {};
    resume_stored(now);
    return;
  }
  // Only when the credentials have not worked since startup. Otherwise anyone who can disturb the network
  // could open the setup network, and a restarted access point would do the same.
  if (!has_worked_ && !setup_ && !setup_fallback_used_ && failures_ >= kFallbackAttempts) {
    setup_fallback_used_ = true;
    show_setup(false, now);
  }
  if (setup_) {
    wait(kSetupRetry, now);
    return;
  }
  const int64_t last = station_only_ ? kLastRetryStationOnly : kLastRetry;
  int64_t delay = kFirstRetry;
  for (int i = 1; i < failures_ && delay < last; ++i) delay *= 2;
  wait(delay < last ? delay : last, now);
}

// After credentials that did not work.
void Machine::resume_stored(int64_t now) {
  failures_ = 0;
  if (has_stored_) {
    if (setup_) restart_window(now);
    wait(setup_ ? kSetupRetry : kFirstRetry, now);
    return;
  }
  station_ = Station::kIdle;
  step_at_ = kNever;
  if (setup_) {
    restart_window(now);
    update_radio();
  } else {
    show_setup(false, now);
  }
}

void Machine::on_connected(int64_t now) {
  if (station_ != Station::kConnecting) return;
  station_ = Station::kConnected;
  step_at_ = kNever;
  failures_ = 0;
  error_ = LANOT_NET_ERROR_NONE;
  has_worked_ = true;
  link_.connected = true;
  link_.connected_at = now;
  link_.rssi = 0;
  const bool was_trial = trial_;
  if (trial_) {
    trial_ = false;
    stored_ = candidate_;
    has_stored_ = true;
    candidate_ = {};
    radio_.store(&stored_);
  }
  if (setup_ && (was_trial || !setup_manual_)) {
    setup_closing_ = true;
    setup_until_ = now + kSetupGrace;
  }
  radio_.notify(LANOT_NET_EVENT_UP);
}

void Machine::on_disconnected(lanot_net_error_t error, int64_t now, uint8_t reason) {
  if (station_ == Station::kConnecting) {
    failed(error, now);
  } else if (station_ == Station::kConnected) {
    link_.connected = false;
    ++link_.disconnects;
    link_.lost_at = now;
    link_.reason = reason;
    link_.lost_rssi = link_.rssi;
    wait(kFirstRetry, now);
    radio_.notify(LANOT_NET_EVENT_DOWN);
  }
}

void Machine::on_signal(int rssi) {
  if (!link_.connected || rssi >= 0 || rssi < INT8_MIN) return;
  link_.rssi = static_cast<int8_t>(rssi);
  if (link_.rssi < link_.lowest_rssi) link_.lowest_rssi = link_.rssi;
}

void Machine::on_address_lost(int64_t now) {
  if (station_ != Station::kConnected) return;
  radio_.disconnect();
  on_disconnected(LANOT_NET_ERROR_TIMEOUT, now);
}

// --- Setup network ---

void Machine::show_setup(bool manual, int64_t now) {
  if (station_only_) return;
  const bool opened = !setup_;
  setup_ = true;
  setup_manual_ = manual;
  setup_closing_ = false;
  if (opened) setup_clients_ = 0;
  restart_window(now);
  update_radio();
  if (opened) radio_.notify(LANOT_NET_EVENT_SETUP_OPENED);
}

void Machine::close_setup(int64_t now) {
  cancel_scan();
  setup_ = false;
  setup_closing_ = false;
  setup_clients_ = 0;
  setup_until_ = kNever;
  if (station_ == Station::kWaiting) {
    failures_ = 0;
    step_at_ = now + kFirstRetry;
  }
  update_radio();
  radio_.notify(LANOT_NET_EVENT_SETUP_CLOSED);
}

void Machine::on_setup_client(bool joined, int64_t now) {
  if (!setup_) return;
  if (joined) {
    ++setup_clients_;
    if (!setup_closing_) restart_window(now);
  } else if (setup_clients_ > 0) {
    --setup_clients_;
  }
}

// --- Scan ---

void Machine::scan(int64_t now) {
  if (!can_scan()) return;
  scan_until_ = now + kScanTimeout;
  update_radio();
  if (!radio_.start_scan()) on_scan_done();
}

void Machine::on_scan_done() {
  if (!scanning()) return;
  scan_until_ = kNever;
  update_radio();
}

// The caller updates the radio.
void Machine::cancel_scan() {
  if (!scanning()) return;
  scan_until_ = kNever;
  radio_.stop_scan();
}

// --- User ---

void Machine::set_credentials(const Credentials& credentials, int64_t now) {
  cancel_scan();  // the pause below is also for the radio to get over it
  const bool was_connected = station_ == Station::kConnected;
  link_.connected = false;
  if (was_connected || station_ == Station::kConnecting) radio_.disconnect();
  candidate_ = credentials;
  trial_ = true;
  failures_ = 0;
  error_ = LANOT_NET_ERROR_NONE;
  if (setup_) {
    setup_closing_ = false;
    restart_window(now);
  }
  // The pause lets the answer to the command out, and events from the old connection pass by.
  wait(kFirstRetry, now);
  if (was_connected) radio_.notify(LANOT_NET_EVENT_DOWN);
}

void Machine::forget(int64_t now) {
  cancel_scan();
  const bool was_connected = station_ == Station::kConnected;
  link_.connected = false;
  if (was_connected || station_ == Station::kConnecting) radio_.disconnect();
  stored_ = {};
  candidate_ = {};
  has_stored_ = false;
  trial_ = false;
  has_worked_ = false;
  failures_ = 0;
  error_ = LANOT_NET_ERROR_NONE;
  station_ = Station::kIdle;
  step_at_ = kNever;
  radio_.store(nullptr);
  if (was_connected) radio_.notify(LANOT_NET_EVENT_DOWN);
  show_setup(false, now);
}

void Machine::open_setup(int64_t now) { show_setup(true, now); }

void Machine::tick(int64_t now) {
  if (now >= setup_until_) {
    if (trial_) {
      restart_window(now);
    } else {
      close_setup(now);
    }
  }
  if (now >= scan_until_) {
    cancel_scan();
    update_radio();
  }
  if (now < step_at_) return;
  if (station_ == Station::kConnecting) {
    radio_.disconnect();
    failed(LANOT_NET_ERROR_TIMEOUT, now);
  } else if (station_ == Station::kWaiting) {
    if (setup_clients_ > 0 && !trial_) {
      step_at_ = now + kSetupRetry;  // someone is using the setup network
    } else if (scanning()) {
      step_at_ = now + kFirstRetry;
    } else {
      attempt(now);
    }
  }
}

}  // namespace prometheus::net
