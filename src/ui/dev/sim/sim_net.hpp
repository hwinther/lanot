// lanot_net.h without a radio: the commands and the state machine are the firmware's own, the networks are made up.
#pragma once

#include "lanot/lanot_net.h"

// In place of lanot_net_start(). Without credentials it opens the setup network, like a new device.
void sim_net_start(const lanot_net_config_t& config, bool has_credentials);

// Lets the time since the last call pass. The simulator has one thread, so this is also what makes things happen.
void sim_net_advance();
