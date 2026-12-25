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

namespace {

// Open: it finds out what is connected, and forgets nothing.
bool rescan_command(void* ctx, const char* command, const lanot_args_t*, lanot_reply_t*) {
  if (strcmp(command, "rescan") != 0) return false;
  static_cast<ModuleManager*>(ctx)->rescan();
  return true;
}

}  // namespace

lanot_err_t ModuleManager::load(const DeviceConfig& config, const BoardProfile& board) {
  unload();
  config_ = &config;
  board_ = &board;
  count_ = config.module_count();
  lanot_err_t result = LANOT_OK;
  for (size_t i = 0; i < count_; ++i) {
    status_[i] = config.module_enabled(i) ? start_instance(i) : LANOT_ERR_NOT_SUPPORTED;
    const bool failed =
        status_[i] != LANOT_OK && status_[i] != LANOT_ERR_NO_RESPONSE && config.module_enabled(i);
    if (failed && result == LANOT_OK) result = status_[i];
  }
  if (lanot_custom_command_register("rescan", LANOT_OPEN, rescan_command, this) != LANOT_OK) {
    lanot_log(LANOT_LOG_ERROR, "no room for the command rescan");
  }
  return result;
}

void ModuleManager::rescan() {
  for (size_t i = 0; i < count_; ++i) {
    if (!config_->module_enabled(i)) continue;
    if (status_[i] != LANOT_OK) {
      status_[i] = start_instance(i);
      if (status_[i] != LANOT_OK) continue;
    } else if (!instance_present(i)) {
      remove_instance(i);
      status_[i] = LANOT_ERR_NO_RESPONSE;
    } else {
      continue;
    }
    char message[96];
    snprintf(message, sizeof message, "%s: %s %s", status_[i] == LANOT_OK ? "added" : "removed",
             config_->module_type(i), config_->module_name(i));
    lanot_log(LANOT_LOG_WARN, message);
  }
}

void ModuleManager::unload() {
  if (config_ != nullptr) lanot_custom_command_unregister(rescan_command, this);
  while (count_ > 0) remove_instance(--count_);
  g_core.pin_use_count = 0;
  config_ = nullptr;
  board_ = nullptr;
}

lanot_err_t ModuleManager::start_instance(size_t index) {
  const lanot_module_t* module = find_module(config_->module_type(index));
  lanot_err_t error = LANOT_ERR_NOT_FOUND;
  if (module != nullptr) {
    const ModuleConfig module_config(*config_, index, *board_);
    g_core.instance = index + 1;
    error = module->probe(&module_config, &root_);
    g_core.instance = 0;
    if (error != LANOT_OK) remove_instance(index);
  }
  if (error == LANOT_OK) return error;
  char message[96];
  if (error == LANOT_ERR_NO_RESPONSE) {
    snprintf(message, sizeof message, "not connected: %s %s", config_->module_type(index), config_->module_name(index));
    lanot_log(LANOT_LOG_INFO, message);
  } else {
    snprintf(message, sizeof message, "module %s %s not started: error 0x%x", config_->module_type(index),
             config_->module_name(index), static_cast<unsigned>(error));
    lanot_log(LANOT_LOG_ERROR, message);
  }
  return error;
}

bool ModuleManager::instance_present(size_t index) {
  for (NodeSlot& slot : g_core.nodes) {
    if (!slot.used || slot.instance != index + 1 || slot.module->check == nullptr) continue;
    // one disturbed transfer is not a device that is gone
    if (slot.module->check(slot.node()) != LANOT_OK && slot.module->check(slot.node()) != LANOT_OK) return false;
  }
  return true;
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
