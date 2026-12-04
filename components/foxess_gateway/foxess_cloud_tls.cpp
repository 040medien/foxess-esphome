#include "esphome/core/defines.h"

#ifdef USE_FOXESS_CLOUD_RELAY
#include "foxess_cloud_tls.h"

#include "mbedtls/sha256.h"

namespace esphome::foxess_gateway {

PinnedCloudTls::PinnedCloudTls() {
  mbedtls_ssl_config_init(&config_);
  mbedtls_ssl_init(&ssl_);
}

PinnedCloudTls::~PinnedCloudTls() {
  mbedtls_ssl_free(&ssl_);
  mbedtls_ssl_config_free(&config_);
}

bool PinnedCloudTls::setup(int (*random)(void *, unsigned char *, size_t), void *random_context, void *io,
                           mbedtls_ssl_send_t *send, mbedtls_ssl_recv_t *recv) {
  if (mbedtls_ssl_config_defaults(&config_, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                  MBEDTLS_SSL_PRESET_DEFAULT) != 0) return false;
  // The leaf pin is the trust anchor, including for self-signed certificates.
  mbedtls_ssl_conf_authmode(&config_, MBEDTLS_SSL_VERIFY_OPTIONAL);
  mbedtls_ssl_conf_min_tls_version(&config_, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(&config_, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_rng(&config_, random, random_context);
  if (mbedtls_ssl_setup(&ssl_, &config_) != 0) return false;
  mbedtls_ssl_set_bio(&ssl_, io, send, recv, nullptr);
  return true;
}

PinnedCloudTls::Handshake PinnedCloudTls::handshake(const std::string &current, const std::string &next) {
  const int result = mbedtls_ssl_handshake(&ssl_);
  if (result == MBEDTLS_ERR_SSL_WANT_READ) return Handshake::WANT_READ;
  if (result == MBEDTLS_ERR_SSL_WANT_WRITE) return Handshake::WANT_WRITE;
  if (result != 0) return Handshake::TLS_ERROR;
  const auto *peer = mbedtls_ssl_get_peer_cert(&ssl_);
  if (!peer || !peer->raw.len) return Handshake::MISSING_CERT;
  unsigned char digest[32];
  if (mbedtls_sha256(peer->raw.p, peer->raw.len, digest, 0) != 0) return Handshake::TLS_ERROR;
  char hex[65]{};
  constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(digest); ++i) {
    hex[2 * i] = digits[digest[i] >> 4];
    hex[2 * i + 1] = digits[digest[i] & 15];
  }
  verified_ = current == hex || next == hex;
  return verified_ ? Handshake::VERIFIED : Handshake::PIN_MISMATCH;
}

namespace {
RelayIo io_result(int value) {
  if (value > 0) return {RelayIoStatus::DATA, static_cast<size_t>(value)};
  if (value == MBEDTLS_ERR_SSL_WANT_READ) return {RelayIoStatus::WANT_READ};
  if (value == MBEDTLS_ERR_SSL_WANT_WRITE) return {RelayIoStatus::WANT_WRITE};
  return {RelayIoStatus::END};
}
}

RelayIo TlsRelayStream::read(uint8_t *data, size_t size) {
  return io_result(mbedtls_ssl_read(&ssl_, data, size));
}
RelayIo TlsRelayStream::write(const uint8_t *data, size_t size) {
  return io_result(mbedtls_ssl_write(&ssl_, data, size));
}
bool TlsRelayStream::ready(RelayWait wait) const {
  if (wait == RelayWait::NONE) return true;
  return wait == RelayWait::READ ? readable_ : writable_;
}
bool TlsRelayStream::buffered() const {
  return mbedtls_ssl_get_bytes_avail(&ssl_) != 0;
}

}  // namespace esphome::foxess_gateway
#endif
