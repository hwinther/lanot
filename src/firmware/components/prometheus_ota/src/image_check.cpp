#include "prometheus_ota/image_check.hpp"

namespace prometheus::ota {

const char* ImageCheck::update(const lanot_net_status_t& status, bool serving, uint32_t uptime_seconds) {
  // The address tells that the radio really is on; setup_open only that it should be.
  const bool setup_works = status.setup_open && status.ip[0] != '\0';
  if (setup_works) setup_worked_ = true;
  if (status.error != LANOT_NET_ERROR_NONE && status.error != LANOT_NET_ERROR_NOT_FOUND) network_seen_ = true;
  if (!serving) return nullptr;

  if (status.mode == LANOT_NET_CONNECTED) return "it is on the network";
  if (setup_works && status.ssid[0] == '\0' && !status.credentials_unusable) {
    return "there are no credentials, and the setup network is up";
  }
  if (uptime_seconds >= kFallbackSeconds && setup_worked_ && !network_seen_ &&
      status.error == LANOT_NET_ERROR_NOT_FOUND) {
    return "the network is not there, and the setup network worked";
  }
  return nullptr;
}

}  // namespace prometheus::ota
