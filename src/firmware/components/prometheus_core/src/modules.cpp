#include "prometheus/modules.hpp"

#include <cstdio>
#include <cstring>

#include "core_state.hpp"

namespace prometheus {

size_t module_count() { return g_core.module_count; }

const lanot_module_t* module_at(size_t index) { return index < g_core.module_count ? g_core.modules[index] : nullptr; }

const lanot_module_t* find_module(const char* name) {
  for (size_t i = 0; i < g_core.module_count; ++i) {
    if (strcmp(g_core.modules[i]->name, name) == 0) return g_core.modules[i];
  }
  return nullptr;
}

lanot_err_t ModuleManager::load(const DeviceConfig& config, const BoardProfile& board) {
  unload();
  lanot_err_t result = LANOT_OK;
  count_ = config.module_count();
  for (size_t i = 0; i < count_; ++i) {
    if (!config.module_enabled(i)) {
      status_[i] = LANOT_ERR_NOT_SUPPORTED;
      continue;
    }
    const lanot_module_t* module = find_module(config.module_type(i));
    if (module == nullptr) {
      status_[i] = LANOT_ERR_NOT_FOUND;
    } else {
      const ModuleConfig module_config(config, i, board);
      g_core.instance = i + 1;
      status_[i] = module->probe(&module_config, &root_);
      g_core.instance = 0;
      if (status_[i] != LANOT_OK) remove_instance(i);
    }
    if (status_[i] != LANOT_OK) {
      char message[96];
      snprintf(message, sizeof message, "module %s %s not started: error 0x%x", config.module_type(i),
               config.module_name(i), static_cast<unsigned>(status_[i]));
      lanot_log(LANOT_LOG_ERROR, message);
      if (result == LANOT_OK) result = status_[i];
    }
  }
  return result;
}

void ModuleManager::unload() {
  while (count_ > 0) remove_instance(--count_);
}

void ModuleManager::remove_instance(size_t index) {
  // children first; removing one can make its parent removable
  bool progress = true;
  while (progress) {
    progress = false;
    for (NodeSlot& slot : g_core.nodes) {
      if (!slot.used || slot.instance != index + 1 || slot.node()->first_child() != nullptr) continue;
      if (slot.module->remove != nullptr) slot.module->remove(slot.node());
      lanot_node_destroy(slot.node());
      progress = true;
    }
  }
}

}  // namespace prometheus
