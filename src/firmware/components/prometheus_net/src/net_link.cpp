#include "net_link.hpp"

namespace prometheus::net {

const char* reason_name(uint8_t reason, Sdk sdk) {
  switch (reason) {
    case 0: return "address lost";
    case 1: return "unspecified";
    case 2: return "auth expired";
    case 3: return "deauthenticated, leaving";
    case 4: return "inactivity";
    case 5: return "too many stations";
    case 6: return "not authenticated";
    case 7: return "not associated";
    case 8: return "disassociated, leaving";
    case 14: return "MIC failure";
    case 15: return "4-way handshake timeout";
    case 16: return "group key timeout";
    case 23: return "802.1X auth failed";
    case 200: return "beacon timeout";
    case 201: return "no AP found";
    case 202: return "auth fail";
    case 203: return "association fail";
    case 204: return "handshake timeout";
    case 205: return "connection fail";
    case 206: return "AP TSF reset";
  }
  if (sdk == Sdk::kEsp8266) return reason == 207 ? "basic rate not supported" : "other";
  switch (reason) {
    case 207: return "roaming";
    case 208: return "association comeback too long";
    case 209: return "SA query timeout";
    case 210: return "no AP with this security";
    case 211: return "no AP with this auth mode";
    case 212: return "no AP with enough signal";
  }
  return "other";
}

lanot_net_link_t describe_link(const LinkHistory& history, int64_t now, Sdk sdk) {
  const auto seconds_since = [now](int64_t then) { return now > then ? static_cast<uint32_t>((now - then) / 1000) : 0; };
  lanot_net_link_t link = {};
  link.connected = history.connected;
  if (history.connected) link.connected_s = seconds_since(history.connected_at);
  link.disconnects = history.disconnects;
  link.lowest_rssi = history.lowest_rssi;
  if (history.disconnects > 0) {
    link.last_disconnect_s = seconds_since(history.lost_at);
    link.reason = history.reason;
    link.last_rssi = history.lost_rssi;
    link.reason_name = reason_name(history.reason, sdk);
  }
  return link;
}

}  // namespace prometheus::net
