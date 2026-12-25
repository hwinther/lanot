// Sizes of the buffers for updates. Each can be overridden with a compile definition, for chips with less memory.
#pragma once

#include <cstddef>

// The URL of the source, with the terminating zero.
#ifndef LANOT_OTA_MAX_URL
#define LANOT_OTA_MAX_URL 256
#endif
// Pieces in which an image is read back for the checksum; on the stack. Each piece can cost a tick or two, because the
// task waits for the other core and the idle task then keeps the rest of the tick.
#ifndef LANOT_OTA_VERIFY_CHUNK
#define LANOT_OTA_VERIFY_CHUNK 2048
#endif
// The rest is only there while an update runs.
#ifndef LANOT_OTA_RECEIVE_BUFFER
#define LANOT_OTA_RECEIVE_BUFFER 2048
#endif
// Has to hold the request line; the addresses that GitHub redirects downloads to are over 1000 characters.
#ifndef LANOT_OTA_SEND_BUFFER
#define LANOT_OTA_SEND_BUFFER 3072
#endif
#ifndef LANOT_OTA_STACK
#define LANOT_OTA_STACK 8192
#endif

namespace prometheus::ota {

constexpr size_t kMaxSourceUrl = LANOT_OTA_MAX_URL;
constexpr size_t kVerifyChunk = LANOT_OTA_VERIFY_CHUNK;

}  // namespace prometheus::ota
