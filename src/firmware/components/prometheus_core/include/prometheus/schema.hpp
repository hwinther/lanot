// Descriptions of the device as JSON.
#pragma once

#include "prometheus/command_table.hpp"
#include "prometheus/sink.hpp"

namespace prometheus {

// The bodies of /schema and /schemauri, same bytes as the Python version.
void write_schema(const CommandTable& table, TextSink& sink);
void write_schema_uri(const CommandTable& table, TextSink& sink);

// For a new endpoint; not served by JsonApi yet. Adds to each method what a generic UI needs:
//
//   {"version": 1, "device": "NodeTest", "nodes": [{"path": "root.adc1", "class": "Adc", "methods": [
//     {"name": "read", "url": "api/adc1/read", "command": "ar", "replies": true, "kind": "read",
//      "type": "int", "unit": null,
//      "args": [{"name": "x", "type": "int", "required": false, "unit": null}]}]}]}
//
// kind: read, write (settable; reads without arguments), action.
// type: none, bool, int, float, string, any.
void write_extended_schema(const CommandTable& table, const Node& root, TextSink& sink);

}  // namespace prometheus
