// The command `stats`: free memory, and the stack that each task has never used.
#pragma once

#include "lanot/lanot_core.h"

namespace prometheus {

// Adds the command, for the console and the network. Call it after core_init. `cap` does not show it.
lanot_err_t register_stats_command();

}  // namespace prometheus
