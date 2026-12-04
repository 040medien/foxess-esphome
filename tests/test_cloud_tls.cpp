#include "foxess_cloud_tls.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <deque>
#include <string>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"

using esphome::foxess_gateway::PinnedCloudTls;
using esphome::foxess_gateway::RelayIoStatus;
using esphome::foxess_gateway::RelayWait;
using esphome::foxess_gateway::TlsRelayStream;

namespace {
struct Wire {
  std::deque<unsigned char> incoming;
  Wire *peer{nullptr};
  bool writable{true};

  static int send(void *ctx, const unsigned char *data, size_t size) {
    auto &wire = *static_cast<Wire *>(ctx);
    if (!wire.writable) return MBEDTLS_ERR_SSL_WANT_WRITE;
    auto &queue = wire.peer->incoming;
    const auto sent = std::min<size_t>(size, 521);
    queue.insert(queue.end(), data, data + sent);
    return static_cast<int>(sent);
  }
  static int recv(void *ctx, unsigned char *data, size_t size) {
    auto &queue = static_cast<Wire *>(ctx)->incoming;
    if (queue.empty()) return MBEDTLS_ERR_SSL_WANT_READ;
    const auto received = std::min({size, queue.size(), size_t{211}});
    for (size_t i = 0; i < received; ++i) {
      data[i] = queue.front();
      queue.pop_front();
    }
    return static_cast<int>(received);
  }
};

void exercise(const char *cert_file, const char *key_file, const std::string &current, const std::string &next,
              bool expect_trust) {
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context rng;
  mbedtls_x509_crt cert;
  mbedtls_pk_context key;
  mbedtls_ssl_config config;
  mbedtls_ssl_context server;
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&rng);
  mbedtls_x509_crt_init(&cert);
  mbedtls_pk_init(&key);
  mbedtls_ssl_config_init(&config);
  mbedtls_ssl_init(&server);
  assert(mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &entropy, nullptr, 0) == 0);
  assert(mbedtls_x509_crt_parse_file(&cert, cert_file) == 0);
  assert(mbedtls_pk_parse_keyfile(&key, key_file, nullptr, mbedtls_ctr_drbg_random, &rng) == 0);
  assert(mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT) == 0);
  mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &rng);
  assert(mbedtls_ssl_conf_own_cert(&config, &cert, &key) == 0);
  assert(mbedtls_ssl_setup(&server, &config) == 0);
  Wire client_wire, server_wire;
  client_wire.peer = &server_wire;
  server_wire.peer = &client_wire;
  mbedtls_ssl_set_bio(&server, &server_wire, Wire::send, Wire::recv, nullptr);
  {
    PinnedCloudTls client;
    assert(client.setup(mbedtls_ctr_drbg_random, &rng, &client_wire, Wire::send, Wire::recv));
    using State = PinnedCloudTls::Handshake;
    State status = State::WANT_READ;
    int peer_status = MBEDTLS_ERR_SSL_WANT_READ;
    for (int i = 0; i < 100 && (status == State::WANT_READ || status == State::WANT_WRITE); ++i) {
      assert(!client.stream());
      status = client.handshake(current, next);
      if (peer_status != 0) peer_status = mbedtls_ssl_handshake(&server);
      assert(peer_status == 0 || peer_status == MBEDTLS_ERR_SSL_WANT_READ || peer_status == MBEDTLS_ERR_SSL_WANT_WRITE);
    }
    assert(peer_status == 0);
    std::array<unsigned char, 5> payload{{0, 0x7e, 0xe7, 0xff, 0}}, received{};
    if (auto *stream = client.stream()) {
      assert(expect_trust && status == State::VERIFIED);
      TlsRelayStream cloud_stream(*stream);
      client_wire.writable = false;
      assert(cloud_stream.write(payload.data(), payload.size()).status == RelayIoStatus::WANT_WRITE);
      cloud_stream.set_ready(false, false);
      assert(!cloud_stream.ready(RelayWait::WRITE));
      assert(mbedtls_ssl_write(&server, payload.data(), payload.size()) == static_cast<int>(payload.size()));
      cloud_stream.set_ready(true, false);
      assert(cloud_stream.read(received.data(), 2).size == 2);
      assert(cloud_stream.buffered());
      assert(cloud_stream.read(received.data() + 2, received.size() - 2).size == received.size() - 2);
      assert(received == payload && !cloud_stream.buffered());
      client_wire.writable = true;
      assert(cloud_stream.write(payload.data(), payload.size()).size == payload.size());
      received.fill(0);
      assert(mbedtls_ssl_read(&server, received.data(), received.size()) == static_cast<int>(received.size()));
      assert(received == payload);
    } else {
      assert(!expect_trust && status == State::PIN_MISMATCH);
      assert(mbedtls_ssl_read(&server, received.data(), received.size()) == MBEDTLS_ERR_SSL_WANT_READ);
    }
  }
  mbedtls_ssl_free(&server);
  mbedtls_ssl_config_free(&config);
  mbedtls_pk_free(&key);
  mbedtls_x509_crt_free(&cert);
  mbedtls_ctr_drbg_free(&rng);
  mbedtls_entropy_free(&entropy);
}
}  // namespace

int main(int argc, char **argv) {
  assert(argc == 4);
  const std::string mismatch(64, '0');
  exercise(argv[1], argv[2], argv[3], "", true);
  exercise(argv[1], argv[2], mismatch, argv[3], true);
  exercise(argv[1], argv[2], mismatch, "", false);
}
