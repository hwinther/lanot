#include "prometheus/schema.hpp"

#include <cstring>

#include "prometheus/json.hpp"

namespace prometheus {

namespace {

// The Python version uses logical_path.replace('root.', ''), which also hits names that end in "root":
// both root.subroot.a and root.suba become "suba". Kept, because clients use these keys.
void schema_key(const Node& node, char (&key)[kMaxPath]) {
  char path[kMaxPath];
  node.logical_path(path, sizeof path);
  const char* in = path;
  char* out = key;
  while (*in != '\0') {
    if (strncmp(in, "root.", 5) == 0) {
      in += 5;
    } else {
      *out++ = *in++;
    }
  }
  *out = '\0';
}

bool has_key(const CommandEntry& entry, const char* key) {
  char other[kMaxPath];
  schema_key(*entry.node, other);
  return strcmp(other, key) == 0;
}

void write_path(const Node& node, TextSink& sink) {
  char path[kMaxPath];
  node.logical_path(path, sizeof path);
  write_json_string(sink, path);
}

void write_url(const CommandEntry& entry, TextSink& sink) {
  char url[kMaxUrl];
  entry.url(url, sizeof url);
  write_json_string(sink, url);
}

void write_optional(TextSink& sink, const char* text) {
  if (text != nullptr) {
    write_json_string(sink, text);
  } else {
    sink.write("null");
  }
}

const char* auth_name(lanot_auth_t auth) {
  switch (auth) {
    case LANOT_OPEN: return "open";
    case LANOT_SIGNED: return "signed";
    case LANOT_SIGNED_ARGS: return "signed_args";
    case LANOT_SIGNED_OR_SETUP:
    case LANOT_KEY_OR_SETUP: return "signed_or_setup";  // the same for a client
    case LANOT_LOCAL: return "local";
  }
  return "signed";
}

const char* kind_name(lanot_kind_t kind) {
  switch (kind) {
    case LANOT_READ: return "read";
    case LANOT_WRITE: return "write";
    case LANOT_ACTION: return "action";
  }
  return "action";
}

const char* type_name(lanot_type_t type) {
  switch (type) {
    case LANOT_TYPE_NONE: return "none";
    case LANOT_TYPE_BOOL: return "bool";
    case LANOT_TYPE_INT: return "int";
    case LANOT_TYPE_FLOAT: return "float";
    case LANOT_TYPE_STRING: return "string";
    case LANOT_TYPE_ANY: return "any";
  }
  return "any";
}

// All methods of the entries that share `key`. A method name that comes twice is written once, at the
// first position with the last URL.
void write_methods(const CommandTable& table, size_t first, const char* key, TextSink& sink) {
  bool separator = false;
  for (size_t i = first; i < table.size(); ++i) {
    if (!has_key(table[i], key)) continue;
    const char* name = table[i].command->name;
    bool seen = false;
    for (size_t j = first; j < i && !seen; ++j) {
      seen = strcmp(table[j].command->name, name) == 0 && has_key(table[j], key);
    }
    if (seen) continue;
    size_t last = i;
    for (size_t j = i + 1; j < table.size(); ++j) {
      if (strcmp(table[j].command->name, name) == 0 && has_key(table[j], key)) last = j;
    }
    if (separator) sink.write(", ");
    separator = true;
    write_json_string(sink, name);
    sink.write(": ");
    write_url(table[last], sink);
  }
}

void write_extended_method(const CommandEntry& entry, TextSink& sink) {
  const lanot_command_t& command = *entry.command;
  sink.write("{\"name\": ");
  write_json_string(sink, command.name);
  sink.write(", \"url\": ");
  write_url(entry, sink);
  sink.write(", \"command\": ");
  write_json_string(sink, entry.key);
  sink.write(command.replies ? ", \"replies\": true" : ", \"replies\": false");
  sink.write(", \"kind\": ");
  write_json_string(sink, kind_name(command.kind));
  sink.write(", \"type\": ");
  write_json_string(sink, type_name(command.type));
  sink.write(", \"unit\": ");
  write_optional(sink, command.unit);
  if (command.auth != LANOT_OPEN) {
    sink.write(", \"auth\": ");
    write_json_string(sink, auth_name(static_cast<lanot_auth_t>(command.auth)));
  }
  sink.write(", \"args\": [");
  for (const lanot_arg_t* arg = command.args; arg != nullptr && arg->name != nullptr; ++arg) {
    if (arg != command.args) sink.write(", ");
    sink.write("{\"name\": ");
    write_json_string(sink, arg->name);
    sink.write(", \"type\": ");
    write_json_string(sink, type_name(arg->type));
    sink.write(arg->required ? ", \"required\": true" : ", \"required\": false");
    sink.write(", \"unit\": ");
    write_optional(sink, arg->unit);
    sink.write("}");
  }
  sink.write("]}");
}

}  // namespace

void write_schema(const CommandTable& table, TextSink& sink) {
  bool separator = false;
  sink.write("{");
  for (size_t i = 0; i < table.size(); ++i) {
    char key[kMaxPath];
    schema_key(*table[i].node, key);
    bool seen = false;
    for (size_t j = 0; j < i && !seen; ++j) {
      seen = table[j].node == table[i].node || has_key(table[j], key);
    }
    if (seen) continue;
    if (separator) sink.write(", ");
    separator = true;
    write_json_string(sink, key);
    sink.write(": {\"methods\": {");
    write_methods(table, i, key, sink);
    sink.write("}, \"class\": ");
    write_json_string(sink, table[i].node->class_name());
    sink.write(", \"path\": ");
    write_path(*table[i].node, sink);
    sink.write("}");
  }
  sink.write("}");
}

void write_schema_uri(const CommandTable& table, TextSink& sink) {
  sink.write("[");
  for (size_t i = 0; i < table.size(); ++i) {
    if (i != 0) sink.write(", ");
    write_url(table[i], sink);
  }
  sink.write("]");
}

void write_extended_schema(Dispatcher& dispatcher, TextSink& sink) {
  const CommandTable& table = dispatcher.table();
  sink.write("{\"version\": 1, \"device\": ");
  write_json_string(sink, dispatcher.root().class_name());
  if (dispatcher.name().get()[0] != '\0') {
    sink.write(", \"name\": ");
    write_json_string(sink, dispatcher.name().get());
  }
  sink.write(", \"nodes\": [");
  bool separator = false;
  for (size_t i = 0; i < table.size(); ++i) {
    const Node* node = table[i].node;
    bool seen = false;
    for (size_t j = 0; j < i && !seen; ++j) seen = table[j].node == node;
    if (seen) continue;
    if (separator) sink.write(", ");
    separator = true;
    sink.write("{\"path\": ");
    write_path(*node, sink);
    sink.write(", \"class\": ");
    write_json_string(sink, node->class_name());
    sink.write(", \"methods\": [");
    for (size_t j = i; j < table.size(); ++j) {
      if (table[j].node != node) continue;
      if (j != i) sink.write(", ");
      write_extended_method(table[j], sink);
    }
    sink.write("]}");
  }
  sink.write("], \"commands\": [");
  lanot_auth_t auth = LANOT_SIGNED;
  const char* name = nullptr;
  for (size_t i = 0; (name = dispatcher.other_command(i, &auth)) != nullptr; ++i) {
    if (i != 0) sink.write(", ");
    sink.write("{\"command\": ");
    write_json_string(sink, name);
    sink.write(", \"auth\": ");
    write_json_string(sink, auth_name(auth));
    sink.write("}");
  }
  sink.write("]}");
}

}  // namespace prometheus
