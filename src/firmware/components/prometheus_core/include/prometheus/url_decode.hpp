// Percent-decoding of one argument name or value in a URL. Only for HTTP; frames are never decoded.
#pragma once

#include <cstddef>

namespace prometheus {

// Replaces %XX in place, which never makes the text longer. `+` is a plus, as in RFC 3986, and not a space as in
// HTML forms. Returns false for text that has to be refused, and leaves it half decoded then:
//   - a % without two hexadecimal digits after it
//   - a result that is not valid UTF-8
//   - an escape together with a control character (U+0000 to U+001F, U+007F to U+009F). Unescaped ones pass, as in
//     the Python version.
bool url_decode(char* text);

// Whether valid UTF-8 has a control character in it.
bool has_control(const char* text, size_t length);

}  // namespace prometheus
