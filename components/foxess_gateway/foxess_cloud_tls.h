#pragma once

#include <string>

#include "mbedtls/ssl.h"
#include "foxess_relay.h"

namespace esphome::foxess_gateway {

// The application stream becomes accessible only after the handshake and pin
// verification. Transport readiness and the deadline belong to the caller.
class PinnedCloudTls {
 public:
  enum class Handshake { WANT_READ, WANT_WRITE, VERIFIED, TLS_ERROR, MISSING_CERT, PIN_MISMATCH };
  PinnedCloudTls();
  ~PinnedCloudTls();
  PinnedCloudTls(const PinnedCloudTls &) = delete;
  PinnedCloudTls &operator=(const PinnedCloudTls &) = delete;

  bool setup(int (*random)(void *, unsigned char *, size_t), void *random_context, void *io,
             mbedtls_ssl_send_t *send, mbedtls_ssl_recv_t *recv);
  Handshake handshake(const std::string &current, const std::string &next);
  mbedtls_ssl_context *stream() { return verified_ ? &ssl_ : nullptr; }

 private:
  mbedtls_ssl_config config_;
  mbedtls_ssl_context ssl_;
  bool verified_{false};
};

class TlsRelayStream : public RelayStream {
 public:
  explicit TlsRelayStream(mbedtls_ssl_context &ssl) : ssl_(ssl) {}
  RelayIo read(uint8_t *data, size_t size) override;
  RelayIo write(const uint8_t *data, size_t size) override;
  bool ready(RelayWait wait) const override;
  bool buffered() const override;
  void set_ready(bool readable, bool writable) { readable_ = readable; writable_ = writable; }

 private:
  mbedtls_ssl_context &ssl_;
  bool readable_{false}, writable_{false};
};

}  // namespace esphome::foxess_gateway
