// SHA-256 and ECDSA with the mbedTLS 2.16 of ESP8266_RTOS_SDK, which is in the image already because WPA3 needs it.
// Also compiled by src/firmware/test/lx106, which measures its stack and heap.
#pragma once

#include "mbedtls/ecdsa.h"
#include "mbedtls/sha256.h"
#include "prometheus_ota/image_trailer.hpp"

namespace prometheus::ota {

class MbedtlsCrypto final : public Crypto {
 public:
  MbedtlsCrypto() { mbedtls_sha256_init(&hash_); }
  ~MbedtlsCrypto() { mbedtls_sha256_free(&hash_); }
  MbedtlsCrypto(const MbedtlsCrypto&) = delete;
  MbedtlsCrypto& operator=(const MbedtlsCrypto&) = delete;

  bool sha256_begin() override { return mbedtls_sha256_starts_ret(&hash_, 0) == 0; }
  bool sha256_update(const void* data, size_t length) override {
    return mbedtls_sha256_update_ret(&hash_, static_cast<const uint8_t*>(data), length) == 0;
  }
  bool sha256_end(uint8_t (&digest)[kDigestSize]) override { return mbedtls_sha256_finish_ret(&hash_, digest) == 0; }

  // Out of memory is a failure like any other: the answer is only yes when everything was calculated.
  bool verify_p256(const uint8_t (&key)[kP256KeySize], const uint8_t (&digest)[kDigestSize],
                   const uint8_t (&signature)[kP256SignatureSize]) override {
    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_mpi r;
    mbedtls_mpi s;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&point);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    const bool right = mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
                       mbedtls_ecp_point_read_binary(&group, &point, key, sizeof key) == 0 &&
                       mbedtls_ecp_check_pubkey(&group, &point) == 0 &&
                       mbedtls_mpi_read_binary(&r, signature, 32) == 0 &&
                       mbedtls_mpi_read_binary(&s, signature + 32, 32) == 0 &&
                       mbedtls_ecdsa_verify(&group, digest, sizeof digest, &point, &r, &s) == 0;
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    return right;
  }

 private:
  mbedtls_sha256_context hash_;
};

}  // namespace prometheus::ota
