// The trailer of OTA images: prometheus_ota/image_trailer.hpp. The files come from image_trailer_test.sh, which is
// what to run; the argument is the folder they are in.
#include "prometheus_ota/image_trailer.hpp"

#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>

#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "check.hpp"

// OpenSSL 3 still has the plain functions, and they are the shortest way to a raw key and signature.
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

namespace {

using namespace prometheus::ota;

class OpenSsl : public Crypto {
 public:
  OpenSsl() : context_(EVP_MD_CTX_new()) {}
  ~OpenSsl() { EVP_MD_CTX_free(context_); }
  bool sha256_begin() override { return !broken && EVP_DigestInit_ex(context_, EVP_sha256(), nullptr) == 1; }
  bool sha256_update(const void* data, size_t length) override {
    hashed += length;
    return EVP_DigestUpdate(context_, data, length) == 1;
  }
  bool sha256_end(uint8_t (&digest)[kDigestSize]) override {
    return EVP_DigestFinal_ex(context_, digest, nullptr) == 1;
  }
  bool verify_p256(const uint8_t (&key)[kP256KeySize], const uint8_t (&digest)[kDigestSize],
                   const uint8_t (&signature)[kP256SignatureSize]) override {
    EC_KEY* ec = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
    ECDSA_SIG* sig = ECDSA_SIG_new();
    ECDSA_SIG_set0(sig, BN_bin2bn(signature, 32, nullptr), BN_bin2bn(signature + 32, 32, nullptr));
    const bool ok = EC_KEY_oct2key(ec, key, sizeof key, nullptr) == 1 && ECDSA_do_verify(digest, kDigestSize, sig, ec) == 1;
    ECDSA_SIG_free(sig);
    EC_KEY_free(ec);
    return ok;
  }

  bool broken = false;
  size_t hashed = 0;

 private:
  EVP_MD_CTX* context_;
};

class File : public ImageReader {
 public:
  explicit File(std::string contents) : data(std::move(contents)) {}
  bool read(size_t offset, void* buffer, size_t length) override {
    CHECK(offset <= data.size() && length <= data.size() - offset);
    if (offset > data.size() || length > data.size() - offset || broken) return false;
    memcpy(buffer, data.data() + offset, length);
    return true;
  }
  std::string data;
  bool broken = false;
};

std::string load(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::string data(std::istreambuf_iterator<char>(file), {});
  CHECK(!data.empty());
  return data;
}

ImageError verify(const std::string& data, const PublicKeys& keys, PayloadType type = PayloadType::kApp) {
  File file(data);
  OpenSsl crypto;
  return verify_image(file, data.size(), type, keys, crypto);
}

std::string changed(std::string data, size_t offset, char value) {
  data[offset] = value;
  return data;
}

void test_unsigned(const std::string& app, const std::string& packed) {
  const PublicKeys none;
  CHECK_EQ(packed.size(), app.size() + kMinTrailerSize);
  CHECK_STR(packed.substr(0, app.size()), app);  // so it can still be flashed over USB
  CHECK(verify(packed, none) == ImageError::kNone);
  CHECK(verify(app, none) == ImageError::kNoTrailer);
  CHECK(verify("", none) == ImageError::kNoTrailer);
  CHECK(verify(packed, none, PayloadType::kModule) == ImageError::kPayloadType);

  File file(packed);
  Trailer trailer = {};
  CHECK(read_trailer(file, packed.size(), trailer) == ImageError::kNone);
  CHECK(trailer.payload_type == PayloadType::kApp);
  CHECK_EQ(trailer.algorithm, 0);
  CHECK_EQ(trailer.payload_length, app.size());

  // cut off anywhere, or with something in front or behind
  for (size_t length = 0; length < packed.size(); length += length + 200 < packed.size() ? 97 : 1) {
    CHECK(verify(packed.substr(0, length), none) != ImageError::kNone);
  }
  CHECK(verify(packed + "x", none) != ImageError::kNone);
  CHECK(verify("x" + packed, none) == ImageError::kFormat);
  // any other byte anywhere
  for (size_t i = 0; i < packed.size(); i += i < app.size() ? 131 : 1) {
    CHECK(verify(changed(packed, i, static_cast<char>(packed[i] ^ 1)), none) != ImageError::kNone);
    CHECK(verify(changed(packed, i, static_cast<char>(packed[i] ^ 0x80)), none) != ImageError::kNone);
  }

  OpenSsl crypto;
  file.broken = true;
  CHECK(verify_image(file, packed.size(), PayloadType::kApp, none, crypto) == ImageError::kRead);
  file.broken = false;
  crypto.broken = true;
  CHECK(verify_image(file, packed.size(), PayloadType::kApp, none, crypto) == ImageError::kCrypto);
}

void test_signed(const std::string& app, const std::string& packed, const std::string& signed_image,
                 const std::string& one, const std::string& two) {
  const PublicKeys none;
  const PublicKeys key_one = PublicKeys::parse(one.c_str());
  const PublicKeys key_two = PublicKeys::parse(two.c_str());
  const PublicKeys both = PublicKeys::parse((two + "," + one).c_str());
  CHECK_EQ(both.size(), size_t{2});

  CHECK(verify(signed_image, key_one) == ImageError::kNone);
  CHECK(verify(signed_image, both) == ImageError::kNone);
  CHECK(verify(signed_image, key_two) == ImageError::kUnknownKey);
  CHECK(verify(signed_image, none) == ImageError::kNone);
  CHECK(verify(packed, key_one) == ImageError::kNotSigned);
  CHECK(verify(app, key_one) == ImageError::kNoTrailer);

  const size_t header = app.size();
  const size_t signature = header + kTrailerHeaderSize;
  // every bit of the header and the signature counts
  for (size_t i = header; i < signed_image.size(); ++i) {
    CHECK(verify(changed(signed_image, i, static_cast<char>(signed_image[i] ^ 4)), key_one) != ImageError::kNone);
  }
  CHECK(verify(changed(signed_image, signature + 5, static_cast<char>(signed_image[signature + 5] ^ 1)), key_one) ==
        ImageError::kSignature);
  CHECK(verify(changed(signed_image, 100, static_cast<char>(signed_image[100] ^ 1)), key_one) == ImageError::kDigest);
  // claiming another key does not help, nor another algorithm
  CHECK(verify(changed(signed_image, header + 48, static_cast<char>(signed_image[header + 48] ^ 1)), key_one) ==
        ImageError::kUnknownKey);
  CHECK(verify(changed(signed_image, header + 10, 2), key_one) == ImageError::kAlgorithm);
  CHECK(verify(changed(signed_image, header + 10, 2), none) == ImageError::kNone);
  CHECK(verify(changed(signed_image, header + 10, 0), key_one) == ImageError::kFormat);

  // an image without a valid signature is refused before all of it is hashed
  File file(packed);
  OpenSsl crypto;
  CHECK(verify_image(file, packed.size(), PayloadType::kApp, key_one, crypto) == ImageError::kNotSigned);
  CHECK_EQ(crypto.hashed, size_t{0});
}

void test_keys(const std::string& one) {
  CHECK(PublicKeys::parse("").valid());
  CHECK_EQ(PublicKeys::parse("").size(), size_t{0});
  CHECK(PublicKeys::parse(one.c_str()).valid());
  const std::string bad[] = {"04", one + ",", "," + one, one + one, one + " ", "05" + one.substr(2),
                             one.substr(0, 129), one.substr(0, 129) + "g",
                             one + "," + one + "," + one + "," + one + "," + one};
  for (const std::string& text : bad) {
    const PublicKeys keys = PublicKeys::parse(text.c_str());
    CHECK(!keys.valid());
    CHECK_EQ(keys.size(), size_t{0});
  }
  static_assert(PublicKeys::parse("").valid() && !PublicKeys::parse("0").valid(), "has to work in the compiler");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string dir = std::string(argv[1]) + "/";
  const auto key = [&](const char* name) {
    std::string text = load(dir + name);
    return text.substr(0, text.find('\n'));
  };
  const std::string app = load(dir + "app.bin");
  const std::string packed = load(dir + "unsigned.ota");
  test_unsigned(app, packed);
  test_signed(app, packed, load(dir + "signed.ota"), key("one.hex"), key("two.hex"));
  test_keys(key("one.hex"));

  const std::string module = load(dir + "module.ota");
  CHECK(verify(module, PublicKeys(), PayloadType::kModule) == ImageError::kNone);
  CHECK(verify(module, PublicKeys()) == ImageError::kPayloadType);
  const std::string signed_module = load(dir + "module_signed.ota");
  CHECK(verify(signed_module, PublicKeys::parse(key("two.hex").c_str()), PayloadType::kModule) == ImageError::kNone);
  // a signed module is not an image, however good the signature is
  CHECK(verify(signed_module, PublicKeys::parse(key("two.hex").c_str())) == ImageError::kPayloadType);
  return check::report();
}
