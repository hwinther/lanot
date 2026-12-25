// The trailer behind an OTA image or a module: what it is, its hash, and a signature if it has one. The format is
// described in FORMAT.md. No platform dependencies.
#pragma once

#include <cstddef>
#include <cstdint>

namespace prometheus::ota {

constexpr size_t kDigestSize = 32;
constexpr size_t kKeyIdSize = 8;
constexpr size_t kTrailerHeaderSize = 64;
constexpr size_t kTrailerFooterSize = 16;
constexpr size_t kMinTrailerSize = kTrailerHeaderSize + kTrailerFooterSize;
constexpr uint8_t kTrailerVersion = 1;
// Version 3 also names the device, the version and the board of the image, in the part that is signed. For chips where
// those are not at the start of the image, so that they can be checked before the image is fetched. Version 2 had no board
// and was never used.
constexpr uint8_t kNamedTrailerVersion = 3;
constexpr size_t kTrailerNameSize = 32;
constexpr size_t kMaxTrailerHeaderSize = kTrailerHeaderSize + 3 * kTrailerNameSize;

enum class PayloadType : uint8_t { kApp = 1, kModule = 2 };

enum class Algorithm : uint8_t {
  kNone = 0,
  kEcdsaP256Sha256 = 1,  // r and s, 32 bytes each, big endian
};
constexpr size_t kP256SignatureSize = 64;
constexpr size_t kP256KeySize = 65;  // 0x04, x, y
// A file for a device that asks for version 3 and a signature always ends with a trailer of this size.
constexpr size_t kNamedTrailerSize = kMaxTrailerHeaderSize + kP256SignatureSize + kTrailerFooterSize;

struct Trailer {
  PayloadType payload_type;
  uint8_t algorithm;  // may be one that this firmware does not know
  uint32_t payload_length;
  uint8_t payload_digest[kDigestSize];
  uint8_t key_id[kKeyIdSize];
  uint16_t signature_length;
  char project[kTrailerNameSize];  // all three end with a zero, and are empty in version 1
  char version[kTrailerNameSize];
  char board[kTrailerNameSize];
};

// The public keys that updates have to be signed with, from CONFIG_LANOT_OTA_PUBLIC_KEYS or, on ESP8266,
// LANOT_OTA_PUBLIC_KEY: up to kMax keys of 130
// hexadecimal digits, separated by commas. None means that signatures are not required.
class PublicKeys {
 public:
  static constexpr size_t kMax = 4;

  // constexpr, so that a mistake in the configuration stops the build instead of the updates.
  static constexpr PublicKeys parse(const char* text) {
    PublicKeys keys;
    if (*text == '\0') return keys;
    while (true) {
      if (keys.size_ == kMax) return invalid();
      for (size_t i = 0; i < kP256KeySize; ++i) {
        const int high = hex(*text);
        if (high < 0) return invalid();
        const int low = hex(*++text);
        if (low < 0) return invalid();
        ++text;
        keys.keys_[keys.size_][i] = static_cast<uint8_t>(high * 16 + low);
      }
      if (keys.keys_[keys.size_][0] != 0x04) return invalid();
      ++keys.size_;
      if (*text == '\0') return keys;
      if (*text++ != ',') return invalid();
    }
  }

  constexpr bool valid() const { return valid_; }
  constexpr size_t size() const { return size_; }
  constexpr const uint8_t* operator[](size_t index) const { return keys_[index]; }

 private:
  static constexpr int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }
  static constexpr PublicKeys invalid() {
    PublicKeys keys;
    keys.valid_ = false;
    return keys;
  }

  uint8_t keys_[kMax][kP256KeySize] = {};
  size_t size_ = 0;
  bool valid_ = true;
};

// The file: a flash partition on the device.
class ImageReader {
 public:
  virtual bool read(size_t offset, void* buffer, size_t length) = 0;

 protected:
  ~ImageReader() = default;
};

// Each call returns false if it could not be done.
class Crypto {
 public:
  virtual bool sha256_begin() = 0;
  virtual bool sha256_update(const void* data, size_t length) = 0;
  virtual bool sha256_end(uint8_t (&digest)[kDigestSize]) = 0;
  // True only if the signature is right.
  virtual bool verify_p256(const uint8_t (&key)[kP256KeySize], const uint8_t (&digest)[kDigestSize],
                           const uint8_t (&signature)[kP256SignatureSize]) = 0;

 protected:
  ~Crypto() = default;
};

enum class ImageError {
  kNone,
  kRead,
  kNoTrailer,        // cut off, or not packed with tools/ota_image.py
  kFormat,           // a later version of the format, or broken
  kPayloadType,      // a module where an image was expected, or the other way round
  kDigest,           // the contents have changed
  kNotSigned,        // a signature is required
  kAlgorithm,        // signed, with an algorithm that this firmware cannot check
  kUnknownKey,       // signed with another key
  kSignature,        // the signature is wrong
  kCrypto,
};
const char* describe(ImageError error);

// `format` in the functions below is the one version of the trailer that is accepted.

// Reads the trailer at the end of a file of `file_length` bytes, without checking hash and signature.
ImageError read_trailer(ImageReader& file, size_t file_length, Trailer& trailer, uint8_t format = kTrailerVersion);

// Trailer, type and signature, which is required here: without keys nothing is accepted. Only reads the trailer, so it
// tells whether a file is worth fetching. It does not tell whether the payload belongs to it; verify_image() does.
ImageError verify_trailer(ImageReader& file, size_t file_length, PayloadType expected, const PublicKeys& keys,
                          Crypto& crypto, uint8_t format, Trailer& trailer);

// Everything: trailer, type, hash, and if there are any `keys`, the signature. Without keys a signature is ignored, so
// that releases can be signed before all devices ask for it.
ImageError verify_image(ImageReader& file, size_t file_length, PayloadType expected, const PublicKeys& keys,
                        Crypto& crypto, uint8_t format = kTrailerVersion);

}  // namespace prometheus::ota
