// Sizes of the fixed buffers in the servers. Each can be overridden with a compile definition.
#pragma once

#include <cstddef>

#include "prometheus/limits.hpp"

// Connections at the same time. A NetworkServer uses at most
// 3 + LANOT_TCP_CLIENTS + LANOT_HTTP_CLIENTS + LANOT_HTTP_WAITING + 1 sockets; the last one is a client being turned away.
#ifndef LANOT_TCP_CLIENTS
#define LANOT_TCP_CLIENTS 3
#endif
#ifndef LANOT_HTTP_CLIENTS
#define LANOT_HTTP_CLIENTS 3
#endif
// HTTP connections that have been accepted and wait for a place. They only take a socket, not a buffer.
#ifndef LANOT_HTTP_WAITING
#define LANOT_HTTP_WAITING 5
#endif
// Client addresses whose rate is remembered.
#ifndef LANOT_CLIENT_ADDRESSES
#define LANOT_CLIENT_ADDRESSES 8
#endif
// Senders with an unfinished frame that are remembered. The Python version keeps three as well.
#ifndef LANOT_UDP_PEERS
#define LANOT_UDP_PEERS 3
#endif
// The largest answer to one command, on every transport. Schemas are sent in pieces and can be longer.
#ifndef LANOT_MAX_REPLY
#define LANOT_MAX_REPLY 2048
#endif
#ifndef LANOT_MAX_DATAGRAM
#define LANOT_MAX_DATAGRAM 1024
#endif
#ifndef LANOT_MAX_REQUEST_LINE
#define LANOT_MAX_REQUEST_LINE 640
#endif
// Headers are counted, not stored.
#ifndef LANOT_MAX_REQUEST_HEADERS
#define LANOT_MAX_REQUEST_HEADERS 8192
#endif

namespace prometheus {

constexpr size_t kTcpClients = LANOT_TCP_CLIENTS;
constexpr size_t kHttpClients = LANOT_HTTP_CLIENTS;
constexpr size_t kHttpWaiting = LANOT_HTTP_WAITING;
constexpr size_t kClientAddresses = LANOT_CLIENT_ADDRESSES;
constexpr size_t kUdpPeers = LANOT_UDP_PEERS;
constexpr size_t kMaxReply = LANOT_MAX_REPLY;
constexpr size_t kMaxDatagram = LANOT_MAX_DATAGRAM;
constexpr size_t kMaxRequestLine = LANOT_MAX_REQUEST_LINE;
constexpr size_t kMaxRequestHeaders = LANOT_MAX_REQUEST_HEADERS;
constexpr size_t kMaxResponseHead = 224;

// `cap` lists every command, and over HTTP it has a head in front and a callback around it.
static_assert(kMaxReply >= kMaxCommands * kMaxKey + kMaxResponseHead + kMaxCallback + 16,
              "LANOT_MAX_REPLY is too small for the answer to cap");

}  // namespace prometheus
