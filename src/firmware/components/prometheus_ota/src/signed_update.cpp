#include "prometheus_ota/signed_update.hpp"

#include <cstring>

namespace prometheus::ota {

namespace {

constexpr char kTooSlow[] = "the download took too long";
constexpr char kCutOff[] = "the download was cut off";
constexpr char kBadAnswer[] = "the server gave an answer that makes no sense";
constexpr char kNotPacked[] = "the file is not packed for OTA, or cut off";

// The end of a file of which nothing else is here yet.
class TailReader : public ImageReader {
 public:
  TailReader(const uint8_t* tail, size_t tail_length, size_t file_length)
      : tail_(tail), start_(file_length - tail_length), end_(file_length) {}
  bool read(size_t offset, void* buffer, size_t length) override {
    if (offset < start_ || offset > end_ || length > end_ - offset) return false;
    memcpy(buffer, tail_ + (offset - start_), length);
    return true;
  }

 private:
  const uint8_t* tail_;
  size_t start_;
  size_t end_;
};

// The slot as it will be once the bytes that are held back are in it.
class CompletedSlot : public ImageReader {
 public:
  CompletedSlot(Slot& slot, const uint8_t* held, size_t held_length)
      : slot_(slot), held_(held), held_length_(held_length) {}
  bool read(size_t offset, void* buffer, size_t length) override {
    if (!slot_.read(offset, buffer, length)) return false;
    for (size_t i = offset; i < held_length_ && i - offset < length; ++i) {
      static_cast<uint8_t*>(buffer)[i - offset] = held_[i];
    }
    return true;
  }

 private:
  Slot& slot_;
  const uint8_t* held_;
  size_t held_length_;
};

}  // namespace

const char* SignedUpdate::run(const char* url, const ReleaseInfo& running) {
  if (!keys_.valid() || keys_.size() == 0) return "there is no public key to check an image with";
  HttpUrl source;
  if (!split_http_url(url, source)) return "the address of the source cannot be used";
  start_ = events_.seconds();
  events_.state(LANOT_OTA_CONNECTING, 0);

  const char* error = fetch_trailer(source);
  connection_.close();
  if (error != nullptr) return error;
  {
    TailReader tail(trailer_, sizeof trailer_, file_length_);
    Trailer trailer;
    const ImageError bad = verify_trailer(tail, file_length_, PayloadType::kApp, keys_, crypto_, kNamedTrailerVersion,
                                          trailer);
    // The only thing that is not there to be read is a trailer of another size
    if (bad != ImageError::kNone) return describe(bad == ImageError::kRead ? ImageError::kFormat : bad);
    events_.offered(trailer.version);
    error = reject_release(running, {trailer.project, trailer.version, trailer.board}, error_);
    if (error != nullptr) return error;
  }

  if (!events_.before_writing()) return "the servers did not stop";
  events_.state(LANOT_OTA_DOWNLOADING, 0);
  error = fetch_image(source);
  connection_.close();
  if (error != nullptr) return error;

  events_.state(LANOT_OTA_VERIFYING, 100);
  error = check_written();
  if (error != nullptr) return error;
  if (!slot_.write(0, held_, sizeof held_) || !slot_.read(0, chunk_, sizeof held_) ||
      memcmp(chunk_, held_, sizeof held_) != 0) {
    slot_.erase_sector(0);
    return "cannot write to flash";
  }
  return nullptr;
}

const char* SignedUpdate::describe_status() {
  if (head_.status >= 300 && head_.status < 400) return "the server redirects, which is not followed";
  constexpr char kText[] = "the server answered with status ";
  size_t length = sizeof kText - 1;
  memcpy(error_, kText, length);
  for (int unit = 100; unit > 0; unit /= 10) error_[length++] = static_cast<char>('0' + head_.status / unit % 10);
  error_[length] = '\0';
  return error_;
}

// Gets at least one byte into chunk_, and tells how many through buffered_.
const char* SignedUpdate::receive(size_t size) {
  buffered_ = 0;
  if (events_.seconds() - start_ > kDeadlineSeconds) return kTooSlow;
  const int count = connection_.receive(chunk_, size < sizeof chunk_ ? size : sizeof chunk_);
  if (count == 0) return kCutOff;
  if (count < 0) return "the connection was lost";
  buffered_ = static_cast<size_t>(count);
  return nullptr;
}

// Leaves the answer in head_, and what came of the body at the start of chunk_.
const char* SignedUpdate::request(const HttpUrl& url, bool trailer_only) {
  if (!connection_.open(url.host, url.port)) return "cannot connect to the server";
  const auto text = [this](const char* part) { return connection_.send(part, strlen(part)); };
  char port[7] = {};
  if (url.port != 80) {
    size_t at = 0;
    port[at++] = ':';
    for (uint32_t unit = 10000; unit > 0; unit /= 10) {
      if (url.port >= unit) port[at++] = static_cast<char>('0' + url.port / unit % 10);
    }
  }
  static_assert(kNamedTrailerSize == 240, "it is in the request below");
  if (!text("GET ") || !(url.path[0] == '/' || text("/")) || !(url.path[0] == '\0' || text(url.path)) ||
      !text(" HTTP/1.1\r\nHost: ") || !text(url.host) || !text(port) ||
      !text("\r\nUser-Agent: lanot\r\nAccept-Encoding: identity\r\nConnection: close\r\n") ||
      (trailer_only && !text("Range: bytes=-240\r\n")) || !text("\r\n")) {
    return "the connection was lost";
  }

  head_ = HttpHead();
  while (head_.state() == HttpHead::State::kMore) {
    const char* error = receive(sizeof chunk_);
    if (error != nullptr) return error;
    const size_t used = head_.feed(reinterpret_cast<const char*>(chunk_), buffered_);
    buffered_ -= used;
    memmove(chunk_, chunk_ + used, buffered_);
  }
  return head_.state() == HttpHead::State::kDone ? nullptr : kBadAnswer;
}

const char* SignedUpdate::fetch_trailer(const HttpUrl& url) {
  const char* error = request(url, true);
  if (error != nullptr) return error;
  if (head_.status != 200 && head_.status != 206) return describe_status();
  if (head_.encoded || (head_.status == 200 && !head_.has_length)) {
    return "the server does not tell the size of the image";
  }
  size_t offset = 0;  // in the file, of what comes next
  if (head_.status == 200) {
    // A server that cannot send a part. The rest is read and thrown away, which costs time but no flash
    file_length_ = head_.length;
  } else {
    if (!head_.has_range || head_.range_last != head_.range_total - 1) return kBadAnswer;
    file_length_ = head_.range_total;
    offset = head_.range_first;
  }
  // An image is a multiple of 16 bytes, and so is its trailer
  if (file_length_ <= sizeof trailer_ + kHeld || file_length_ % 16 != 0) return kNotPacked;
  if (file_length_ > slot_.size()) return "the image does not fit";
  const size_t trailer_start = file_length_ - sizeof trailer_;
  if (offset > trailer_start) return kBadAnswer;

  while (true) {
    size_t count = buffered_;
    if (count > file_length_ - offset) return kBadAnswer;
    const uint8_t* data = chunk_;
    if (offset < trailer_start) {
      const size_t before = trailer_start - offset < count ? trailer_start - offset : count;
      offset += before;
      data += before;
      count -= before;
    }
    if (count > 0) memcpy(trailer_ + (offset - trailer_start), data, count);
    offset += count;
    if (offset == file_length_) return nullptr;
    error = receive(file_length_ - offset);
    if (error != nullptr) return error;
  }
}

const char* SignedUpdate::fetch_image(const HttpUrl& url) {
  const char* error = request(url, false);
  if (error != nullptr) return error;
  if (head_.status != 200) return describe_status();
  if (head_.encoded || !head_.has_length || head_.length != file_length_) return "the file has changed meanwhile";

  size_t filled = buffered_;
  for (size_t offset = 0; offset < file_length_;) {
    const size_t left = file_length_ - offset;
    const size_t size = left < sizeof chunk_ ? left : sizeof chunk_;
    if (filled > size) return kBadAnswer;
    while (filled < size) {
      if (events_.seconds() - start_ > kDeadlineSeconds) return kTooSlow;
      const int count = connection_.receive(chunk_ + filled, size - filled);
      if (count == 0) return kCutOff;
      if (count < 0) return "the connection was lost";
      filled += static_cast<size_t>(count);
    }
    if (offset % Slot::kSector == 0 && !slot_.erase_sector(offset)) return "cannot erase flash";
    size_t skip = 0;
    if (offset == 0) {
      memcpy(held_, chunk_, sizeof held_);
      skip = sizeof held_;
    }
    if (!slot_.write(offset + skip, chunk_ + skip, size - skip)) return "cannot write to flash";
    offset += size;
    filled = 0;
    events_.state(LANOT_OTA_DOWNLOADING, static_cast<int>(static_cast<uint64_t>(offset) * 100 / file_length_));
  }
  return nullptr;
}

// Everything once more, from flash. The trailer also has to be the one that was approved: another signed image, an older
// one or one for another board, may have been sent the second time.
const char* SignedUpdate::check_written() {
  CompletedSlot file(slot_, held_, sizeof held_);
  if (!file.read(file_length_ - sizeof trailer_, chunk_, sizeof trailer_)) return describe(ImageError::kRead);
  if (memcmp(chunk_, trailer_, sizeof trailer_) != 0) return "the file has changed meanwhile";
  const ImageError error = verify_image(file, file_length_, PayloadType::kApp, keys_, crypto_, kNamedTrailerVersion);
  return error == ImageError::kNone ? nullptr : describe(error);
}

}  // namespace prometheus::ota
