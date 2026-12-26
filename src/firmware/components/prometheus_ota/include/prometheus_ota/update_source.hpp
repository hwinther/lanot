// Where updates come from: the address that is stored on the device, or else the one in the configuration in the image. So an
// image that everyone can download needs no address, and a device keeps its own through updates.
#pragma once

#include "lanot/lanot_core.h"
#include "prometheus_ota/ota_limits.hpp"
#include "prometheus_ota/update_rules.hpp"

namespace prometheus::ota {

// Keeps the address while the power is off, as it was given, with {target} and {board} in it. A save is complete or has not
// happened, as with AuthStore.
class SourceStore {
 public:
  // Empty when there is none, or when it cannot be read.
  virtual void load(char (&url)[kMaxSourceUrl]) = 0;
  // An empty one removes it.
  virtual bool save(const char* url) = 0;

 protected:
  ~SourceStore() = default;
};

// What the device accepts, and what it puts in the place of {target} and {board}.
struct SourceRules {
  Scheme scheme;
  const char* target;
  const char* board;
};

// Call it with the platform lock held, or before the servers and the console start.
class UpdateSource {
 public:
  explicit constexpr UpdateSource(const SourceRules& rules) : rules_(rules) {}

  // The one in the configuration, which is not copied. For lanot_ota_set_source().
  lanot_err_t set_built_in(const char* url);
  // Reads the stored one. False if there is one that this firmware cannot use; it then counts as none, and stays stored.
  bool begin(SourceStore& store);
  // For lanot_ota_change_source().
  const char* change(const char* url);

  // Ready to fetch. Empty when there is none.
  const char* url() const { return url_; }
  bool stored() const { return stored_; }
  const char* describe() const;

 private:
  bool expand(const char* url, char (&out)[kMaxSourceUrl]) const;
  void use_built_in();

  const SourceRules& rules_;
  SourceStore* store_ = nullptr;
  const char* built_in_ = nullptr;
  bool stored_ = false;
  char url_[kMaxSourceUrl] = {};
};

// Reads the stored address from NVS. Call it after nvs_flash_init(), also when that failed, and after the configuration has
// been loaded. The address is logged, which only the serial console shows.
void start_source();

// The one in NVS.
SourceStore& nvs_source_store();

}  // namespace prometheus::ota
