// Runs commands, independent of transport: Server.handle_data() in the Python version.
#pragma once

#include <cstddef>

#include "prometheus/args.hpp"
#include "prometheus/command_table.hpp"
#include "prometheus/platform.hpp"
#include "prometheus/reply.hpp"

namespace prometheus {

enum class DispatchResult {
  kIgnored,  // empty command
  kReplied,
  kNoReply,  // it ran, and has nothing to answer
  kUnknown,  // no such command; nothing is answered
};

struct DispatcherOptions {
  bool reset_enabled = true;  // `reset` and `die`
};

// One dispatcher serves all servers of a device.
class Dispatcher {
 public:
  Dispatcher(Node& root, Platform& platform, DispatcherOptions options = DispatcherOptions())
      : root_(root), platform_(platform), options_(options) {}

  // Looks for, in this order: cap, uname, version, sysinfo, uptime; the commands of the tree; die and
  // reset; custom commands. Takes the platform lock.
  DispatchResult handle(const char* command, size_t length, const Args& args, Reply& reply);

  // For a configuration that is read after the dispatcher is made. Call it before the servers start.
  void set_reset_enabled(bool enabled) { options_.reset_enabled = enabled; }

  Platform& platform() { return platform_; }
  // Up to date with the tree. Call it with the lock held, and use the result only while holding it.
  const CommandTable& table();

 private:
  bool builtin(const char* command, Reply& reply);
  DispatchResult run(const CommandEntry& entry, const Args& args, Reply& reply);

  Node& root_;
  Platform& platform_;
  DispatcherOptions options_;
  CommandTable table_;
};

}  // namespace prometheus
