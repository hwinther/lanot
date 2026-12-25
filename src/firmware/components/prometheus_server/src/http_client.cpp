#include "prometheus/http_client.hpp"

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "favicon.hpp"
#include "prometheus/args.hpp"
#include "prometheus/schema.hpp"
#include "socket_util.hpp"

namespace prometheus {

namespace {

constexpr uint32_t kLingerTime = 1000;
constexpr size_t kBodySpace = SendBuffer::capacity() - kMaxResponseHead;
constexpr size_t kSmallestGzip = 18;  // its header and trailer

const char* reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 414: return "URI Too Long";
    case 431: return "Request Header Fields Too Large";
    case 505: return "HTTP Version Not Supported";
    default: return "Internal Server Error";
  }
}

// Keeps one part of the output and counts all of it.
class WindowSink : public TextSink {
 public:
  WindowSink(char* buffer, size_t begin, size_t capacity) : buffer_(buffer), begin_(begin), end_(begin + capacity) {}

  using TextSink::write;
  void write(const char* data, size_t length) override {
    const size_t from = std::max(total_, begin_);
    const size_t to = std::min(total_ + length, end_);
    if (from < to) memcpy(buffer_ + (from - begin_), data + (from - total_), to - from);
    total_ += length;
  }
  size_t total() const { return total_; }

 private:
  char* buffer_;
  size_t begin_;
  size_t end_;
  size_t total_ = 0;
};

uint32_t locked_generation(Platform& platform) {
  LockGuard guard(platform);
  return tree_generation();
}

struct Target {
  const char* path;
  size_t path_length;
  const char* query;
  size_t query_length;

  bool is(const char* other) const { return strlen(other) == path_length && memcmp(path, other, path_length) == 0; }
};

Target split(const HttpRequest& request) {
  const char* path = request.target();
  const size_t length = request.target_length();
  const char* question = static_cast<const char*>(memchr(path, '?', length));
  if (question == nullptr) return {path, length, path + length, 0};
  const size_t path_length = static_cast<size_t>(question - path);
  return {path, path_length, question + 1, length - path_length - 1};
}

}  // namespace

void HttpClient::open(int fd, uint32_t address, uint32_t now) {
  fd_ = fd;
  address_ = address;
  state_ = State::kReceive;
  input_done_ = false;
  body_ = Body::kCommand;
  since_ = last_rx_ = now;
  request_.reset();
  out_.clear();
}

void HttpClient::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}

void HttpClient::step(const HttpContext& context, bool readable, uint32_t now) {
  if (is_open() && state_ == State::kReceive && readable) receive(context, now);
  if (is_open() && state_ == State::kSend) send(context, now);
  if (is_open() && state_ == State::kLinger && readable) discard();
}

void HttpClient::receive(const HttpContext& context, uint32_t now) {
  char data[256];
  const ssize_t count = recv(fd_, data, sizeof data, 0);
  if (count < 0) {
    if (!would_block()) close();
    return;
  }
  if (count == 0) {
    input_done_ = true;
    if (request_.between_headers()) return respond(context, now);
    return close();
  }
  last_rx_ = now;
  const size_t length = static_cast<size_t>(count);
  const size_t used = request_.consume(data, length);
  if (request_.state() == HttpRequest::State::kDone) {
    input_done_ = used == length;
    respond(context, now);
  } else if (request_.state() == HttpRequest::State::kError) {
    respond_empty(context, request_.error(), now);
  }
}

void HttpClient::discard() {
  char data[256];
  const ssize_t count = recv(fd_, data, sizeof data, 0);
  if (count == 0 || (count < 0 && !would_block())) close();
}

HttpStatus HttpClient::write_body(const HttpContext& context, TextSink& sink) {
  if (body_ == Body::kExtended) {
    LockGuard guard(context.dispatcher.platform());
    write_extended_schema(context.dispatcher, sink);
    return HttpStatus::kOk;
  }
  if (body_ == Body::kPage) {
    sink.write(reinterpret_cast<const char*>(context.options.page.data), context.options.page.size);
    return HttpStatus::kOk;
  }
  return JsonApi(context.dispatcher).handle(request_.target(), request_.target_length(), sink,
                                            origin_of(fd_, address_, context.options));
}

void HttpClient::respond_page(const HttpContext& context, uint32_t now) {
  const WebPage& page = context.options.page;
  // The last bytes of a gzip file are the checksum and the length of what is in it
  char etag[2 + 16 + 1] = "\"";
  for (size_t i = 0; i < 8; ++i) snprintf(etag + 1 + 2 * i, 3, "%02x", page.data[page.size - 8 + i]);
  etag[17] = '"';
  // A browser asks every time, and gets the page only when it has another one: after an update, for example
  char headers[96];
  snprintf(headers, sizeof headers, "Content-Encoding: gzip\r\nCache-Control: no-cache\r\nETag: %s\r\n", etag);

  body_ = Body::kPage;
  const bool unchanged = strstr(request_.condition(), etag) != nullptr;
  WindowSink sink(out_.data() + kMaxResponseHead, 0, kBodySpace);
  write_body(context, sink);
  const bool with_body = !unchanged && !request_.is_head();
  begin(context, unchanged ? 304 : 200, "text/html; charset=utf-8", page.size,
        with_body ? std::min(page.size, kBodySpace) : 0, now, headers);
  if (!with_body) body_length_ = 0;  // Content-Length is still that of the page
}

void HttpClient::respond(const HttpContext& context, uint32_t now) {
  const Target target = split(request_);
  if (context.options.page.size >= kSmallestGzip && (target.is("") || target.is("index.html"))) {
    return respond_page(context, now);
  }
  // Only for the page: a command would have to run to know its answer
  if (request_.is_head()) return respond_empty(context, 405, now);

  bool has_callback = false;
  {
    Args query;
    // Decoded, or an encoded name would get past the check for JSONP
    if (!query.parse(target.query, target.query_length, ArgsFormat::kUrl)) return respond_empty(context, 400, now);
    has_callback = query.has("callback");
  }
  if (has_callback && !context.options.cross_origin) return respond_empty(context, 403, now);

  char* body = out_.data() + kMaxResponseHead;
  if (target.is("favicon.ico")) {
    static_assert(kFaviconSize <= kBodySpace, "LANOT_MAX_REPLY is too small for the favicon");
    memcpy(body, kFavicon, kFaviconSize);
    return begin(context, 200, "image/x-icon", kFaviconSize, kFaviconSize, now);
  }

  if (target.is("schema/v2")) {
    if (has_callback) return respond_empty(context, 400, now);  // new, so no old client needs JSONP here
    body_ = Body::kExtended;
  } else if (target.is("schema")) {
    body_ = Body::kSchema;
  } else if (target.is("schemauri")) {
    body_ = Body::kSchemaUri;
  }

  if (body_ == Body::kCommand) {
    // Commands have side effects, so they run once and the answer has to fit.
    BufferSink sink(body, kBodySpace);
    const HttpStatus status = write_body(context, sink);
    // A refused command says why
    if (status != HttpStatus::kOk && status != HttpStatus::kForbidden) {
      return respond_empty(context, static_cast<int>(status), now);
    }
    if (sink.overflowed()) {
      context.dispatcher.platform().log(LANOT_LOG_ERROR, "server: an answer was too long and is not sent");
      return respond_empty(context, 500, now);
    }
    return begin(context, static_cast<int>(status), JsonApi::kContentType, sink.length(), sink.length(), now);
  }

  // Schemas have no side effects: they are written again for each part that is sent, and only that part is
  // kept. This way they can be of any length without a buffer to match.
  generation_ = locked_generation(context.dispatcher.platform());
  WindowSink sink(body, 0, kBodySpace);
  const HttpStatus status = write_body(context, sink);
  if (status != HttpStatus::kOk) return respond_empty(context, static_cast<int>(status), now);
  begin(context, 200, JsonApi::kContentType, sink.total(), std::min(sink.total(), kBodySpace), now);
}

void HttpClient::respond_empty(const HttpContext& context, int status, uint32_t now) {
  begin(context, status, nullptr, 0, 0, now);
}

void HttpClient::begin(const HttpContext& context, int status, const char* content_type, size_t total,
                       size_t buffered, uint32_t now, const char* page_headers) {
  // The generated Python clients read head and body with a single recv(200). So the head has the same bytes
  // as in the Python version, without a `Connection: close`, and goes out together with the body.
  Platform& platform = context.dispatcher.platform();
  char head[kMaxResponseHead];
  int length = 0;
  {
    LockGuard guard(platform);
    length = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nServer: ps-%.32s\r\n%s%s%s%s%s%sContent-Length: %u\r\n\r\n",
                      status, reason(status), platform.info().server_version,
                      // Nobody else needs to read the page: html5ui and the like only read answers
                      context.options.cross_origin && page_headers == nullptr ? "Access-Control-Allow-Origin: *\r\n" : "",
                      status == 405 ? "Allow: GET\r\n" : "", content_type != nullptr ? "Content-Type: " : "",
                      content_type != nullptr ? content_type : "", content_type != nullptr ? "\r\n" : "",
                      page_headers != nullptr ? page_headers : "",
                      static_cast<unsigned>(total));
  }
  if (length < 0 || static_cast<size_t>(length) >= sizeof head) return close();
  const size_t start = kMaxResponseHead - static_cast<size_t>(length);
  memcpy(out_.data() + start, head, static_cast<size_t>(length));
  out_.set(start, kMaxResponseHead + buffered);
  body_length_ = total;
  body_queued_ = buffered;
  state_ = State::kSend;
  since_ = now;
}

void HttpClient::send(const HttpContext& context, uint32_t now) {
  while (true) {
    if (!out_.flush(fd_)) return close();
    if (out_.pending()) return;
    if (body_queued_ == body_length_) break;

    WindowSink sink(out_.data(), body_queued_, SendBuffer::capacity());
    write_body(context, sink);
    if (body_ != Body::kPage &&
        (sink.total() != body_length_ || locked_generation(context.dispatcher.platform()) != generation_)) {
      // The tree changed under way. The client sees fewer bytes than Content-Length and knows it is broken.
      return close();
    }
    const size_t queued = std::min(body_length_ - body_queued_, SendBuffer::capacity());
    out_.set(0, queued);
    body_queued_ += queued;
  }

  if (input_done_) return close();
  shutdown(fd_, SHUT_WR);
  state_ = State::kLinger;
  since_ = now;
}

uint32_t HttpClient::check_time(const HttpContext& context, uint32_t now) {
  if (!is_open()) return UINT32_MAX;
  const ServerOptions& options = context.options;
  if (state_ == State::kReceive) {
    uint32_t left = time_left(since_, options.http_request_timeout, now);
    if (request_.between_headers()) {
      const uint32_t pause = time_left(last_rx_, options.http_header_pause, now);
      if (pause != 0) return std::min(left != 0 ? left : 1, pause);
      respond(context, now);
    } else if (left != 0) {
      return left;
    } else if (!request_.started()) {
      close();  // browsers open connections in advance and may never use them
      return UINT32_MAX;
    } else {
      respond_empty(context, 408, now);
    }
    send(context, now);
    if (!is_open()) return UINT32_MAX;
  }
  const uint32_t left =
      time_left(since_, state_ == State::kSend ? options.http_response_timeout : kLingerTime, now);
  if (left != 0) return left;
  close();
  return UINT32_MAX;
}

}  // namespace prometheus
