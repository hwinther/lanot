// Fetches a signed image over plain HTTP into the slot that is not running. No platform dependencies.
//
// Nothing about the connection is trusted. The trailer comes first and has to carry a valid signature, the name of this
// device and a newer version, before anything is written. What was written is then checked again, read back from flash. The
// first bytes of the image are written last, so at no point is there something in the slot that a bootloader would start
// and that has not been checked.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_ota.h"
#include "prometheus_ota/http_head.hpp"
#include "prometheus_ota/image_trailer.hpp"
#include "prometheus_ota/update_rules.hpp"

namespace prometheus::ota {

class Connection {
 public:
  virtual bool open(const char* host, uint16_t port) = 0;
  virtual bool send(const char* data, size_t length) = 0;
  // Waits a limited time. Returns the number of bytes, 0 when the other side closed, less than 0 for an error or silence.
  virtual int receive(void* buffer, size_t size) = 0;
  // Also called when it is not open.
  virtual void close() = 0;

 protected:
  ~Connection() = default;
};

class Slot : public ImageReader {
 public:
  static constexpr size_t kSector = 4096;
  virtual size_t size() = 0;
  virtual bool erase_sector(size_t offset) = 0;
  // Offset, length and `data` are aligned to 4 bytes.
  virtual bool write(size_t offset, const void* data, size_t length) = 0;

 protected:
  ~Slot() = default;
};

class UpdateEvents {
 public:
  virtual uint32_t seconds() = 0;
  virtual void state(lanot_ota_state_t state, int percent) = 0;
  // The signature of the trailer is right, and it says this version.
  virtual void offered(const char* version) = 0;
  // There is something to install: the place to free memory. False stops the update.
  virtual bool before_writing() = 0;

 protected:
  ~UpdateEvents() = default;
};

struct RunningImage {
  const char* project;
  const char* version;
};

// Over a kilobyte: not for a stack. One object is for one update.
class SignedUpdate {
 public:
  // For all of it, however slowly the server sends
  static constexpr uint32_t kDeadlineSeconds = 300;

  SignedUpdate(Connection& connection, Slot& slot, Crypto& crypto, UpdateEvents& events, const PublicKeys& keys)
      : connection_(connection), slot_(slot), crypto_(crypto), events_(events), keys_(keys) {}

  // Returns nullptr when the slot has an image that may be started, or why not. The text is valid as long as this object.
  const char* run(const char* url, const RunningImage& running);

 private:
  static constexpr size_t kChunk = 1024;
  static constexpr size_t kHeld = 16;

  const char* fetch_trailer(const HttpUrl& url);
  const char* fetch_image(const HttpUrl& url);
  const char* check_written();
  const char* request(const HttpUrl& url, bool trailer_only);
  const char* receive(size_t size);
  const char* describe_status();

  Connection& connection_;
  Slot& slot_;
  Crypto& crypto_;
  UpdateEvents& events_;
  const PublicKeys& keys_;
  uint32_t start_ = 0;
  size_t file_length_ = 0;
  HttpHead head_;
  size_t buffered_ = 0;  // bytes of the body in chunk_ that came with the head
  char error_[48];
  alignas(4) uint8_t held_[kHeld];
  alignas(4) uint8_t trailer_[kNamedTrailerSize];
  alignas(4) uint8_t chunk_[kChunk];
};

}  // namespace prometheus::ota
