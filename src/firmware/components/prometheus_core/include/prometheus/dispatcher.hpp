// Runs commands, independent of transport: Server.handle_data() in the Python version.
#pragma once

#include <cstddef>

#include "prometheus/args.hpp"
#include "prometheus/auth.hpp"
#include "prometheus/command_table.hpp"
#include "prometheus/device_name.hpp"
#include "prometheus/platform.hpp"
#include "prometheus/reply.hpp"

namespace prometheus {

enum class DispatchResult {
  kIgnored,  // empty command
  kReplied,
  kNoReply,  // it ran, and has nothing to answer
  kUnknown,  // no such command; nothing is answered
  kRefused,  // it needs a signature; the reply says what is wrong
};

struct DispatcherOptions {
  bool reset_enabled = true;  // `reset` and `die`
};

// One dispatcher serves all servers of a device.
class Dispatcher {
 public:
  Dispatcher(Node& root, Platform& platform, DispatcherOptions options = DispatcherOptions())
      : root_(root), platform_(platform), options_(options) {}

  // Looks for, in this order: cap, uname, version, sysinfo, uptime, auth; the commands of the tree; die, reset,
  // key and name; custom commands. Takes the platform lock. Runs a command only if its lanot_auth_t allows it.
  DispatchResult handle(const char* command, size_t length, const Args& args, Reply& reply,
                        Origin origin = Origin::kNetwork);

  // For a configuration that is read after the dispatcher is made. Call it before the servers start.
  void set_reset_enabled(bool enabled) { options_.reset_enabled = enabled; }

  // Call begin() on it before the servers start.
  Authenticator& auth() { return auth_; }
  // The name of this one device. The same goes for it.
  DeviceName& name() { return name_; }

  // The commands outside the tree that have a lanot_auth_t: `index` from 0 until it returns nullptr.
  const char* other_command(size_t index, lanot_auth_t* auth) const;

  Platform& platform() { return platform_; }
  const Node& root() const { return root_; }
  // Up to date with the tree. Call it with the lock held, and use the result only while holding it.
  const CommandTable& table();

 private:
  bool builtin(const char* command, Reply& reply);
  DispatchResult run(const CommandEntry& entry, const Args& args, Reply& reply);
  // Whether the command may not run. That has been answered then.
  __attribute__((noinline)) bool refused(const char* command, const Args& args, lanot_auth_t auth, Origin origin, Reply& reply);

  Node& root_;
  Platform& platform_;
  DispatcherOptions options_;
  CommandTable table_;
  Authenticator auth_;
  DeviceName name_;
  uint32_t refusals_ = 0;       // since the last message about them
  uint64_t next_message_at_ = 0;  // in seconds since the start
};

}  // namespace prometheus
