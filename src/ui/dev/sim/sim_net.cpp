#include "sim_net.hpp"

#include <time.h>

#include <algorithm>
#include <cstring>

#include "lanot/lanot_net.h"
#include "net_machine.hpp"
#include "net_text.hpp"

using namespace prometheus::net;

namespace {

constexpr int64_t kConnectTime = 2000;
constexpr char kAddress[] = "192.0.2.10";
constexpr char kSetupAddress[] = "192.168.4.1";  // as on the real chips

int64_t now_ms() {
  timespec now = {};
  clock_gettime(CLOCK_MONOTONIC, &now);
  return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

class SimNetwork final : public Radio {
 public:
  void start(const lanot_net_config_t& config, bool has_credentials) {
    config_ = config;
    time_ = now_ms();
    Credentials stored;
    make_credentials("Simulated network", nullptr, &stored);
    machine_.start(has_credentials ? &stored : nullptr, time_);
  }

  void advance() {
    const int64_t now = now_ms();
    while (std::min(outcome_at_, machine_.next()) <= now) {
      time_ = std::min(outcome_at_, machine_.next());
      if (outcome_at_ > machine_.next()) {
        machine_.tick(time_);
        continue;
      }
      outcome_at_ = Machine::kNever;
      if (outcome_ == LANOT_NET_ERROR_NONE) {
        machine_.on_connected(time_);
      } else {
        machine_.on_disconnected(outcome_, time_);
      }
    }
    time_ = now;
  }

  Machine& machine() { return machine_; }
  int64_t time() const { return time_; }

  void set_radio(bool, bool) override {}
  // Any network works, except "missing" and with a password that starts with "wrong"
  bool connect(const Credentials& credentials) override {
    outcome_ = strcmp(credentials.ssid, "missing") == 0            ? LANOT_NET_ERROR_NOT_FOUND
               : strncmp(credentials.password, "wrong", 5) == 0 ? LANOT_NET_ERROR_AUTH
                                                                : LANOT_NET_ERROR_NONE;
    outcome_at_ = time_ + kConnectTime;
    return true;
  }
  void disconnect() override { outcome_at_ = Machine::kNever; }
  void store(const Credentials*) override {}
  void notify(lanot_net_event_t event) override {
    if (config_.callback != nullptr) config_.callback(config_.callback_ctx, event);
  }

 private:
  lanot_net_config_t config_ = {};
  Machine machine_{*this, LANOT_NET_SETUP_WINDOW_DEFAULT_S * 1000};
  int64_t time_ = 0;
  int64_t outcome_at_ = Machine::kNever;
  lanot_net_error_t outcome_ = LANOT_NET_ERROR_NONE;
};

SimNetwork g_network;

}  // namespace

void sim_net_start(const lanot_net_config_t& config, bool has_credentials) { g_network.start(config, has_credentials); }

void sim_net_advance() { g_network.advance(); }

lanot_err_t lanot_net_get_status(lanot_net_status_t* status) {
  g_network.advance();
  const Machine& machine = g_network.machine();
  *status = {};
  status->mode = machine.mode();
  status->error = machine.error();
  status->setup_open = machine.setup_open();
  const Credentials* active = machine.active();
  if (active != nullptr) strcpy(status->ssid, active->ssid);
  if (status->mode == LANOT_NET_CONNECTED) {
    strcpy(status->ip, kAddress);
    status->rssi = -58;
  } else if (machine.setup_open()) {
    strcpy(status->ip, kSetupAddress);
  }
  return LANOT_OK;
}

lanot_err_t lanot_net_set_credentials(const char* ssid, const char* password) {
  Credentials credentials;
  if (!make_credentials(ssid, password, &credentials)) return LANOT_ERR_INVALID_ARG;
  g_network.advance();
  g_network.machine().set_credentials(credentials, g_network.time());
  return LANOT_OK;
}

lanot_err_t lanot_net_forget(void) {
  g_network.advance();
  g_network.machine().forget(g_network.time());
  return LANOT_OK;
}

lanot_err_t lanot_net_open_setup(void) {
  g_network.advance();
  g_network.machine().open_setup(g_network.time());
  return LANOT_OK;
}
