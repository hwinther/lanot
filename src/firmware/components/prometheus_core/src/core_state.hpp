// Global state behind the C interface. One device runs one core.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"
#include "prometheus/limits.hpp"
#include "prometheus/node.hpp"
#include "prometheus/platform.hpp"

namespace prometheus {

struct NodeSlot {
  alignas(Node) unsigned char memory[sizeof(Node)];
  const lanot_module_t* module;
  size_t instance;  // see CoreState::instance
  bool used;

  Node* node() { return reinterpret_cast<Node*>(memory); }
};

struct CustomCommand {
  lanot_custom_command_t handler;
  void* ctx;
};

// Zero initialised at load time, because modules may register from constructors that run before main().
struct CoreState {
  Platform* platform;
  Hal* hal;
  const lanot_module_t* modules[kMaxModules];
  size_t module_count;
  CustomCommand custom_commands[kMaxCustomCommands];
  size_t custom_command_count;
  NodeSlot nodes[kMaxNodes];
  size_t instance;  // the module instance being probed, counted from 1; 0 outside probe
  uint32_t tree_generation;
};

extern CoreState g_core;

}  // namespace prometheus
