#include "prometheus/json_api.hpp"

#include <cstring>

#include "prometheus/schema.hpp"

namespace prometheus {

namespace {

// The callback is written into the answer, so only accept what a JavaScript function reference needs.
bool valid_callback(const char* text) {
  size_t length = 0;
  for (const char* p = text; *p != '\0'; ++p) {
    const char c = *p;
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                    c == '$' || c == '.' || c == '[' || c == ']';
    if (!ok || ++length >= kMaxCallback) return false;
  }
  return length > 0;
}

bool equals(const char* text, size_t length, const char* other) {
  return strlen(other) == length && memcmp(text, other, length) == 0;
}

}  // namespace

HttpStatus JsonApi::handle(const char* target, size_t length, TextSink& sink, Origin origin) {
  const char* question = static_cast<const char*>(memchr(target, '?', length));
  const size_t path_length = question != nullptr ? static_cast<size_t>(question - target) : length;
  Args query;
  if (question != nullptr && !query.parse(question + 1, length - path_length - 1, ArgsFormat::kUrl)) {
    return HttpStatus::kBadRequest;
  }

  const char* callback = query.string("callback");
  if (query.has("callback") && (callback == nullptr || !valid_callback(callback))) return HttpStatus::kBadRequest;

  char key[kMaxKey];
  bool is_url = false;
  {
    LockGuard guard(dispatcher_.platform());
    const CommandTable& table = dispatcher_.table();
    const CommandEntry* entry = table.find_url(target, path_length);
    const bool schema = equals(target, path_length, "schema");
    if (entry != nullptr) {
      is_url = true;
      strcpy(key, entry->key);
    } else if (schema || equals(target, path_length, "schemauri")) {
      if (callback != nullptr) {
        sink.write(callback);
        sink.write("(");
      }
      schema ? write_schema(table, sink) : write_schema_uri(table, sink);
      if (callback != nullptr) sink.write(")");
      return HttpStatus::kOk;
    }
  }

  // Anything else is tried as a command, so /cap and /bv work as well.
  Reply reply(sink, ReplyFormat::kJson, callback);
  const DispatchResult result = is_url ? dispatcher_.handle(key, strlen(key), query, reply, origin)
                                       : dispatcher_.handle(target, path_length, query, reply, origin);
  if (result == DispatchResult::kIgnored || result == DispatchResult::kUnknown) return HttpStatus::kNotFound;
  if (result == DispatchResult::kRefused) return HttpStatus::kForbidden;
  if (!reply.sent()) reply.none();
  return HttpStatus::kOk;
}

}  // namespace prometheus
