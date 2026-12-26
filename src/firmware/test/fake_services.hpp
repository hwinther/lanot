// What the modules "Network" and "Ota" need from the chip, for tests that load the configuration of a real device. Include
// it in one file of a program.
#pragma once

#include "lanot/lanot_net.h"
#include "lanot/lanot_ota.h"
#include "prometheus_ota/update_rules.hpp"

// The module "Network" is real, what is behind it is not.
lanot_err_t lanot_net_get_status(lanot_net_status_t* status) {
  *status = {};
  return LANOT_OK;
}
lanot_err_t lanot_net_get_link(lanot_net_link_t* link) {
  *link = {};
  return LANOT_OK;
}
lanot_err_t lanot_net_set_credentials(const char*, const char*) { return LANOT_OK; }
lanot_err_t lanot_net_forget(void) { return LANOT_OK; }
lanot_err_t lanot_net_open_setup(void) { return LANOT_OK; }
lanot_err_t lanot_net_scan(void) { return LANOT_OK; }
lanot_err_t lanot_net_network(size_t, char (*)[LANOT_NET_SSID_SIZE]) { return LANOT_ERR_INVALID_STATE; }
// Nor behind the module "Ota", except the check of the URL.
lanot_err_t lanot_ota_set_source(const char* url) {
  char out[prometheus::ota::kMaxSourceUrl];
  return prometheus::ota::make_source_url(url, "esp32s31", "esp32-s31-coreboard", out) ? LANOT_OK : LANOT_ERR_INVALID_ARG;
}
const char* lanot_ota_change_source(const char*) { return "Cannot store the address"; }
const char* lanot_ota_describe_source(void) { return "none"; }
lanot_ota_start_t lanot_ota_start(void) { return LANOT_OTA_NO_SOURCE; }
void lanot_ota_get_status(lanot_ota_status_t* status) { *status = {}; }
bool lanot_ota_on_trial(void) { return false; }
