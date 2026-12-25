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

size_t header_size(uint8_t format) {
  return format == kNamedTrailerVersion ? kMaxTrailerHeaderSize : kTrailerHeaderSize;
}

// Printable text with nothing but zeros behind it, at least one of them.
bool read_name(const uint8_t* field, char (&out)[kTrailerNameSize]) {
  size_t length = 0;
  while (length < kTrailerNameSize && field[length] > ' ' && field[length] < 0x7F) ++length;
  if (length == 0 || length == kTrailerNameSize || !all_zero(field + length, kTrailerNameSize - length)) return false;
  memcpy(out, field, kTrailerNameSize);
  return true;
}

// The first header_size(format) bytes of `header` get what is signed.
ImageError read_parts(ImageReader& file, size_t file_length, uint8_t format, Trailer& trailer,
                      uint8_t (&header)[kMaxTrailerHeaderSize]) {
  trailer = {};
  const size_t signed_size = header_size(format);
  const size_t min_size = signed_size + kTrailerFooterSize;
  if (file_length < min_size) return ImageError::kNoTrailer;
  uint8_t footer[kTrailerFooterSize];
  if (!file.read(file_length - sizeof footer, footer, sizeof footer)) return ImageError::kRead;
  if (memcmp(footer + 12, kEndMagic, sizeof kEndMagic) != 0) return ImageError::kNoTrailer;
  const size_t length = get32(footer);
  if (length < min_size || length > file_length || !all_zero(footer + 4, 8)) return ImageError::kFormat;

  if (!file.read(file_length - length, header, signed_size)) return ImageError::kRead;
  if (memcmp(header, kMagic, sizeof kMagic) != 0 || header[8] != format) return ImageError::kFormat;
  trailer.payload_type = static_cast<PayloadType>(header[9]);
  trailer.algorithm = header[10];
  trailer.payload_length = get32(header + 12);
  memcpy(trailer.payload_digest, header + 16, kDigestSize);
  memcpy(trailer.key_id, header + 48, kKeyIdSize);
  trailer.signature_length = get16(header + 56);
  if (header[11] != 0 || !all_zero(header + 58, 6)) return ImageError::kFormat;
  if (trailer.payload_length != file_length - length || trailer.payload_length == 0) return ImageError::kFormat;
  if (length != min_size + padded(trailer.signature_length)) return ImageError::kFormat;
  if (trailer.algorithm == static_cast<uint8_t>(Algorithm::kNone) &&
      (trailer.signature_length != 0 || !all_zero(trailer.key_id, kKeyIdSize))) {
    return ImageError::kFormat;
  }
  if (format == kNamedTrailerVersion && (!read_name(header + kTrailerHeaderSize, trailer.project) ||
                                         !read_name(header + kTrailerHeaderSize + kTrailerNameSize, trailer.version) ||
                                         !read_name(header + kTrailerHeaderSize + 2 * kTrailerNameSize, trailer.board))) {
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

ImageError check_signature(ImageReader& file, const Trailer& trailer, const uint8_t (&header)[kMaxTrailerHeaderSize],
                           uint8_t format, const PublicKeys& keys, Crypto& crypto) {
  if (!keys.valid()) return ImageError::kUnknownKey;
  if (trailer.algorithm == static_cast<uint8_t>(Algorithm::kNone)) return ImageError::kNotSigned;
  if (trailer.algorithm != static_cast<uint8_t>(Algorithm::kEcdsaP256Sha256)) return ImageError::kAlgorithm;
  if (trailer.signature_length != kP256SignatureSize) return ImageError::kFormat;

  uint8_t signature[kP256SignatureSize];
  if (!file.read(trailer.payload_length + header_size(format), signature, sizeof signature)) return ImageError::kRead;
  uint8_t signed_digest[kDigestSize];
  if (!sha256(crypto, header, header_size(format), signed_digest)) return ImageError::kCrypto;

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

ImageError read_trailer(ImageReader& file, size_t file_length, Trailer& trailer, uint8_t format) {
  uint8_t header[kMaxTrailerHeaderSize];
  return read_parts(file, file_length, format, trailer, header);
}

ImageError verify_trailer(ImageReader& file, size_t file_length, PayloadType expected, const PublicKeys& keys,
                          Crypto& crypto, uint8_t format, Trailer& trailer) {
  uint8_t header[kMaxTrailerHeaderSize];
  const ImageError error = read_parts(file, file_length, format, trailer, header);
  if (error != ImageError::kNone) return error;
  if (trailer.payload_type != expected) return ImageError::kPayloadType;
  return check_signature(file, trailer, header, format, keys, crypto);
}

ImageError verify_image(ImageReader& file, size_t file_length, PayloadType expected, const PublicKeys& keys,
                        Crypto& crypto, uint8_t format) {
  Trailer trailer;
  uint8_t header[kMaxTrailerHeaderSize];
  ImageError error = read_parts(file, file_length, format, trailer, header);
  if (error != ImageError::kNone) return error;
  if (trailer.payload_type != expected) return ImageError::kPayloadType;
  if (keys.size() != 0 || !keys.valid()) {
    error = check_signature(file, trailer, header, format, keys, crypto);
    if (error != ImageError::kNone) return error;
  }
  return check_digest(file, trailer, crypto);
}

}  // namespace prometheus::ota
