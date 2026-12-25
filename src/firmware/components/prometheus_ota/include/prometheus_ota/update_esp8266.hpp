// What the main program does for updates on ESP8266, next to lanot_ota.h and confirm.hpp.
#pragma once

namespace prometheus::ota {

// Call it as early in app_main as possible, right after nvs_flash_init(). Counts the starts of an image that is on trial,
// and restarts into the previous one when there were too many. An image that crashes before this is never undone.
void start_trial();

// The servers are stopped while an image is fetched, to have their memory. Each runs in the task of the update.
struct Servers {
  void (*stop)(void* ctx);     // asks them to; called again until they have
  bool (*stopped)(void* ctx);  // their memory is free
  bool (*start)(void* ctx);    // false if that failed; called again then
  void* ctx;
};
// Call it before the configuration is loaded.
void set_servers(const Servers& servers);

}  // namespace prometheus::ota
