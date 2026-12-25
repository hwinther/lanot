// Sizes of the fixed buffers in the core. Each can be overridden with a compile definition.
#pragma once

#include <cstddef>

// One frame, command and arguments together. The Python servers read at most 500 bytes at a time.
#ifndef LANOT_MAX_FRAME
#define LANOT_MAX_FRAME 512
#endif
#ifndef LANOT_MAX_ARGS
#define LANOT_MAX_ARGS 16
#endif
#ifndef LANOT_MAX_COMMANDS
#define LANOT_MAX_COMMANDS 96
#endif
// A prefix and a data value together, such as "ssb", with the terminating zero. A command with a longer one is left out,
// with an error in the log. Every command needs this much in the command table and in each buffer for replies.
#ifndef LANOT_MAX_KEY
#define LANOT_MAX_KEY 16
#endif
// Nodes created by modules.
#ifndef LANOT_MAX_NODES
#define LANOT_MAX_NODES 32
#endif
#ifndef LANOT_MAX_MODULES
#define LANOT_MAX_MODULES 32
#endif
#ifndef LANOT_MAX_CONFIG_TEXT
#define LANOT_MAX_CONFIG_TEXT 2048
#endif
#ifndef LANOT_MAX_CONFIG_OPTIONS
#define LANOT_MAX_CONFIG_OPTIONS 128
#endif
#ifndef LANOT_MAX_BOARD_PINS
#define LANOT_MAX_BOARD_PINS 40
#endif
// At most 10, since the names are i2c0 to i2c9.
#ifndef LANOT_MAX_I2C_BUSES
#define LANOT_MAX_I2C_BUSES 2
#endif

namespace prometheus {

constexpr size_t kMaxFrame = LANOT_MAX_FRAME;
constexpr size_t kMaxArgs = LANOT_MAX_ARGS;
constexpr size_t kMaxCommands = LANOT_MAX_COMMANDS;
constexpr size_t kMaxNodes = LANOT_MAX_NODES;
constexpr size_t kMaxModules = LANOT_MAX_MODULES;
constexpr size_t kMaxConfigText = LANOT_MAX_CONFIG_TEXT;
constexpr size_t kMaxConfigOptions = LANOT_MAX_CONFIG_OPTIONS;
constexpr size_t kMaxBoardPins = LANOT_MAX_BOARD_PINS;

constexpr size_t kMaxCustomCommands = 6;
constexpr int kMaxI2cBuses = LANOT_MAX_I2C_BUSES;
// The rest include the terminating zero.
constexpr size_t kMaxCommandLine = 128;  // the command itself, without arguments
constexpr size_t kMaxName = 24;    // node name
constexpr size_t kMaxPrefix = 8;   // command prefix
constexpr size_t kMaxKey = LANOT_MAX_KEY;  // prefix + data value
constexpr size_t kMaxMethod = 32;  // method name
constexpr size_t kMaxPinName = 16;
constexpr size_t kMaxCallback = 64;
constexpr size_t kMaxDepth = 8;  // levels below the root
constexpr size_t kMaxPath = (kMaxDepth + 1) * kMaxName;
constexpr size_t kMaxUrl = kMaxPath + kMaxMethod;

}  // namespace prometheus
