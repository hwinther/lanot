// Descriptions of the device as JSON.
#pragma once

#include "prometheus/command_table.hpp"
#include "prometheus/dispatcher.hpp"
#include "prometheus/sink.hpp"

namespace prometheus {

// The bodies of /schema and /schemauri, same bytes as the Python version.
void write_schema(const CommandTable& table, TextSink& sink);
void write_schema_uri(const CommandTable& table, TextSink& sink);

// The body of /schema/v2, which JsonApi does not serve. Adds to each method what a generic UI needs:
//
//   {"version": 1, "device": "NodeTest", "nodes": [{"path": "root.adc1", "class": "Adc", "methods": [
//     {"name": "read", "url": "api/adc1/read", "command": "ar", "replies": true, "kind": "read",
//      "type": "int", "unit": null,
//      "args": [{"name": "x", "type": "int", "required": false, "unit": null}]}]}],
//    "commands": [{"command": "reset", "auth": "signed"}]}
//
// kind: read, write (settable; reads without arguments), action.
// type: none, bool, int, float, string, any.
// auth: who may run it, see lanot_auth_t: signed, signed_args, signed_or_setup, local or open. A method without it is open.
// commands: what is not in the tree. There, auth is always given.
//
// After "device" comes "name": "Stue" when the owner has given the device one, see device_name.hpp. "device" is what kind of
// device it is, and stays the same.
//
// Call it with the platform lock held.
void write_extended_schema(Dispatcher& dispatcher, TextSink& sink);

}  // namespace prometheus
