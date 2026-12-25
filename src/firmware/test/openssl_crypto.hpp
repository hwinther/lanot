// The cryptography of an update with OpenSSL, for tests on the host.
#pragma once

#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>

#include "prometheus_ota/image_trailer.hpp"

// OpenSSL 3 still has the plain functions, and they are the shortest way to a raw key and signature.
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

namespace prometheus::ota {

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

}  // namespace prometheus::ota
