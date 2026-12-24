// When a new image is kept: prometheus_ota/image_check.hpp.
#include <cstring>

#include "check.hpp"
#include "prometheus_ota/image_check.hpp"

namespace {

using prometheus::ota::ImageCheck;

constexpr uint32_t kLate = ImageCheck::kFallbackSeconds;

lanot_net_status_t make_status(lanot_net_mode_t mode, const char* ssid, const char* ip, bool setup,
                               lanot_net_error_t error = LANOT_NET_ERROR_NONE) {
  lanot_net_status_t status = {};
  status.mode = mode;
  status.error = error;
  status.setup_open = setup;
  strcpy(status.ssid, ssid);
  strcpy(status.ip, ip);
  return status;
}

const lanot_net_status_t kConnecting = make_status(LANOT_NET_CONNECTING, "home", "", false);
const lanot_net_status_t kConnected = make_status(LANOT_NET_CONNECTED, "home", "192.0.2.7", false);
const lanot_net_status_t kFirstSetup = make_status(LANOT_NET_SETUP, "", "192.168.4.1", true);
// Credentials, the access point is off, and setup has opened after five attempts; later it has closed.
const lanot_net_status_t kNotFoundSetup =
    make_status(LANOT_NET_SETUP, "home", "192.168.4.1", true, LANOT_NET_ERROR_NOT_FOUND);
const lanot_net_status_t kNotFound = make_status(LANOT_NET_CONNECTING, "home", "", false, LANOT_NET_ERROR_NOT_FOUND);

void test_connected() {
  ImageCheck check;
  CHECK(check.update(kConnecting, false, 1) == nullptr);
  CHECK(check.update(kConnected, false, 5) == nullptr);  // the ports are not open
  CHECK(check.update(kConnected, true, 6) != nullptr);
}

void test_connected_after_trouble() {
  ImageCheck check;
  lanot_net_status_t status = kConnecting;
  status.error = LANOT_NET_ERROR_TIMEOUT;
  CHECK(check.update(status, true, 40) == nullptr);
  CHECK(check.update(kConnected, true, 5000) != nullptr);
}

void test_no_credentials() {
  ImageCheck check;
  CHECK(check.update(kFirstSetup, false, 2) == nullptr);
  lanot_net_status_t radio_failed = kFirstSetup;
  radio_failed.ip[0] = '\0';
  CHECK(check.update(radio_failed, true, 3) == nullptr);
  CHECK(check.update(radio_failed, true, kLate) == nullptr);
  CHECK(check.update(kFirstSetup, true, 4) != nullptr);
}

void test_unusable_credentials() {
  ImageCheck check;
  lanot_net_status_t status = kFirstSetup;
  status.credentials_unusable = true;
  CHECK(check.update(status, true, 4) == nullptr);
  CHECK(check.update(status, true, kLate) == nullptr);
  // Entered again, and they work
  status = kConnected;
  status.credentials_unusable = true;
  CHECK(check.update(status, true, kLate + 1) != nullptr);
}

void test_access_point_off() {
  ImageCheck check;
  CHECK(check.update(kNotFoundSetup, true, 40) == nullptr);
  CHECK(check.update(kNotFound, true, kLate - 1) == nullptr);
  CHECK(check.update(kNotFound, false, kLate) == nullptr);
  CHECK(check.update(kNotFound, true, kLate) != nullptr);

  ImageCheck setup_never_worked;
  CHECK(setup_never_worked.update(kNotFound, true, kLate) == nullptr);
}

// The network is there and this image does not get onto it, which may be the fault of the image.
void test_network_refuses() {
  for (const lanot_net_error_t error : {LANOT_NET_ERROR_AUTH, LANOT_NET_ERROR_TIMEOUT, LANOT_NET_ERROR_OTHER}) {
    ImageCheck check;
    lanot_net_status_t status = kNotFoundSetup;
    status.error = error;
    CHECK(check.update(status, true, 40) == nullptr);
    CHECK(check.update(status, true, kLate) == nullptr);
    // Switching the access point off later does not change that
    CHECK(check.update(kNotFound, true, kLate + 100) == nullptr);
  }
}

}  // namespace

int main() {
  test_connected();
  test_connected_after_trouble();
  test_no_credentials();
  test_unusable_credentials();
  test_access_point_off();
  test_network_refuses();
  return check::report();
}
