/* Included before everything else when lwIP is compiled, see ../CMakeLists.txt.
 *
 * Without this hook the first sequence number of a TCP connection follows from the time since the start. Someone on the
 * network could then send commands with the address of another host, such as a client of the setup network, without
 * seeing the answers. ESP-IDF has a hook of its own. The numbers are random because TCP is only used with the radio on. */
#pragma once

#include <stdint.h>

uint32_t esp_random(void);
#define LWIP_HOOK_TCP_ISN(local_ip, local_port, remote_ip, remote_port) esp_random()
