#include "prometheus_ota/image_trailer.hpp"

#include <cstring>

#include "prometheus_ota/ota_limits.hpp"

namespace prometheus::ota {

namespace {

constexpr char kMagic[8] = {'L', 'A', 'N', 'O', 'T', 'I', 'M', 'G'};
constexpr char kEndMagic[4] = {'L', 'N', 'T', 'E'};

uint16_t get16(const uint8_t* data) { return static_cast<uint16_t>(data[0] | data[1] << 8); }
uint32_t get32(const uint8_t* data) {
  return static_cast<uint32_t>(get16(data)) | static_cast<uint32_t>(get16(data + 2)) << 16;
}

bool all_zero(const uint8_t* data, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    if (data[i] != 0) return false;
  }
  return true;
}

size_t padded(size_t length) { return (length + 15) & ~static_cast<size_t>(15); }

// `header` gets the bytes that are signed.
ImageError read_parts(ImageReader& file, size_t file_length, Trailer& trailer, uint8_t (&header)[kTrailerHeaderSize]) {
  if (file_length < kMinTrailerSize) return ImageError::kNoTrailer;
  uint8_t footer[kTrailerFooterSize];
  if (!file.read(file_length - sizeof footer, footer, sizeof footer)) return ImageError::kRead;
  if (memcmp(footer + 12, kEndMagic, sizeof kEndMagic) != 0) return ImageError::kNoTrailer;
  const size_t length = get32(footer);
  if (length < kMinTrailerSize || length > file_length || !all_zero(footer + 4, 8)) return ImageError::kFormat;

  if (!file.read(file_length - length, header, sizeof header)) return ImageError::kRead;
  if (memcmp(header, kMagic, sizeof kMagic) != 0 || header[8] != kTrailerVersion) return ImageError::kFormat;
  trailer.payload_type = static_cast<PayloadType>(header[9]);
  trailer.algorithm = header[10];
  trailer.payload_length = get32(header + 12);
  memcpy(trailer.payload_digest, header + 16, kDigestSize);
  memcpy(trailer.key_id, header + 48, kKeyIdSize);
  trailer.signature_length = get16(header + 56);
  if (header[11] != 0 || !all_zero(header + 58, 6)) return ImageError::kFormat;
  if (trailer.payload_length != file_length - length || trailer.payload_length == 0) return ImageError::kFormat;
  if (length != kMinTrailerSize + padded(trailer.signature_length)) return ImageError::kFormat;
  if (trailer.algorithm == static_cast<uint8_t>(Algorithm::kNone) &&
      (trailer.signature_length != 0 || !all_zero(trailer.key_id, kKeyIdSize))) {
    return ImageError::kFormat;
  }
  return ImageError::kNone;
}

bool sha256(Crypto& crypto, const void* data, size_t length, uint8_t (&digest)[kDigestSize]) {
  return crypto.sha256_begin() && crypto.sha256_update(data, length) && crypto.sha256_end(digest);
}

ImageError check_digest(ImageReader& file, const Trailer& trailer, Crypto& crypto) {
  if (!crypto.sha256_begin()) return ImageError::kCrypto;
  uint8_t chunk[kVerifyChunk];
  for (size_t offset = 0; offset < trailer.payload_length;) {
    const size_t left = trailer.payload_length - offset;
    const size_t count = left < sizeof chunk ? left : sizeof chunk;
    if (!file.read(offset, chunk, count)) return ImageError::kRead;
    if (!crypto.sha256_update(chunk, count)) return ImageError::kCrypto;
    offset += count;
  }
  uint8_t digest[kDigestSize];
  if (!crypto.sha256_end(digest)) return ImageError::kCrypto;
  return memcmp(digest, trailer.payload_digest, kDigestSize) == 0 ? ImageError::kNone : ImageError::kDigest;
}

ImageError check_signature(ImageReader& file, const Trailer& trailer, const uint8_t (&header)[kTrailerHeaderSize],
                           const PublicKeys& keys, Crypto& crypto) {
  if (!keys.valid()) return ImageError::kUnknownKey;
  if (trailer.algorithm == static_cast<uint8_t>(Algorithm::kNone)) return ImageError::kNotSigned;
  if (trailer.algorithm != static_cast<uint8_t>(Algorithm::kEcdsaP256Sha256)) return ImageError::kAlgorithm;
  if (trailer.signature_length != kP256SignatureSize) return ImageError::kFormat;

  uint8_t signature[kP256SignatureSize];
  if (!file.read(trailer.payload_length + kTrailerHeaderSize, signature, sizeof signature)) return ImageError::kRead;
  uint8_t signed_digest[kDigestSize];
  if (!sha256(crypto, header, sizeof header, signed_digest)) return ImageError::kCrypto;

  for (size_t i = 0; i < keys.size(); ++i) {
    uint8_t key[kP256KeySize];
    memcpy(key, keys[i], sizeof key);
    uint8_t id[kDigestSize];
    if (!sha256(crypto, key, sizeof key, id)) return ImageError::kCrypto;
    if (memcmp(id, trailer.key_id, kKeyIdSize) != 0) continue;
    return crypto.verify_p256(key, signed_digest, signature) ? ImageError::kNone : ImageError::kSignature;
  }
  return ImageError::kUnknownKey;
}

}  // namespace

const char* describe(ImageError error) {
  switch (error) {
    case ImageError::kNone: return "ok";
    case ImageError::kRead: return "cannot read the image back";
    case ImageError::kNoTrailer: return "the file is not packed for OTA, or cut off";
    case ImageError::kFormat: return "unknown or broken trailer";
    case ImageError::kPayloadType: return "wrong type of file";
    case ImageError::kDigest: return "wrong checksum";
    case ImageError::kNotSigned: return "not signed";
    case ImageError::kAlgorithm: return "unknown signature algorithm";
    case ImageError::kUnknownKey: return "signed with an unknown key";
    case ImageError::kSignature: return "wrong signature";
    case ImageError::kCrypto: return "cryptography failed";
  }
  return "unknown error";
}

ImageError read_trailer(ImageReader& file, size_t file_length, Trailer& trailer) {
  uint8_t header[kTrailerHeaderSize];
  return read_parts(file, file_length, trailer, header);
}

ImageError verify_image(ImageReader& file, size_t file_length, PayloadType expected, const PublicKeys& keys,
                        Crypto& crypto) {
  Trailer trailer;
  uint8_t header[kTrailerHeaderSize];
  ImageError error = read_parts(file, file_length, trailer, header);
  if (error != ImageError::kNone) return error;
  if (trailer.payload_type != expected) return ImageError::kPayloadType;
  if (keys.size() != 0 || !keys.valid()) {
    error = check_signature(file, trailer, header, keys, crypto);
    if (error != ImageError::kNone) return error;
  }
  return check_digest(file, trailer, crypto);
}

}  // namespace prometheus::ota
