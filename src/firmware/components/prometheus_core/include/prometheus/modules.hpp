// Registered modules, and the ones running on this device.
#pragma once

#include <cstddef>

#include "lanot/lanot_core.h"
#include "prometheus/config.hpp"
#include "prometheus/node.hpp"

extern "C" {
// Led, Digital and Adc.
lanot_err_t lanot_register_builtin_modules(void);
}

namespace prometheus {

size_t module_count();
const lanot_module_t* module_at(size_t index);
const lanot_module_t* find_module(const char* name);

// Starts the modules named in a configuration. Hold the platform lock while calling it if servers run.
class ModuleManager {
 public:
  explicit ModuleManager(Node& root) : root_(root) {}
  ~ModuleManager() { unload(); }
  ModuleManager(const ModuleManager&) = delete;
  ModuleManager& operator=(const ModuleManager&) = delete;

  // Probes every enabled module, in the order of the file. One that fails does not stop the others.
  // Returns the first error; status() tells which.
  lanot_err_t load(const DeviceConfig& config, const BoardProfile& board);
  // Removes all nodes created by load(), the last one first.
  void unload();

  // Per module in the configuration. A disabled module gives LANOT_ERR_NOT_SUPPORTED.
  lanot_err_t status(size_t index) const { return index < count_ ? status_[index] : LANOT_ERR_NOT_FOUND; }

 private:
  void remove_instance(size_t index);

  Node& root_;
  lanot_err_t status_[kMaxNodes] = {};
  size_t count_ = 0;
};

}  // namespace prometheus
