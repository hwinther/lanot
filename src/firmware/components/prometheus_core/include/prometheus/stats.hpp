// The answer to `stats`: how much memory and stack is left. Collecting the numbers is up to the platform.
#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/reply.hpp"

namespace prometheus {

// In bytes. 0 in the last two is left out: not every platform can tell.
struct MemoryStats {
  size_t free;
  size_t lowest;  // that `free` has been since the start
  size_t largest_block;
  size_t with_instruction_memory;  // free, counting what only holds instructions or whole words
};

struct TaskStats {
  const char* name;  // at most kMaxTaskName characters are read
  size_t unused_stack;  // bytes that the task has never used
};

constexpr size_t kMaxTaskName = 16;

// Writes more at the end of the answer, starting with "; ". Such as lanot_net_write_link().
using StatsExtra = void (*)(lanot_reply_t* reply);

// One line, because clients take each line as an answer:
//   191234 free, 180112 lowest, 110580 largest block; unused stack: console 3912, net 2204
void write_stats(const MemoryStats& memory, const TaskStats* tasks, size_t count, Reply& reply,
                 StatsExtra extra = nullptr);

}  // namespace prometheus
