#include "foxess_tls_server.h"
#include "foxess_session.h"
#include "foxess_tcp_keepalive.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <memory>
#include <new>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "esp_system.h"
#ifdef USE_FOXESS_CLOUD_RELAY
#include "esp_random.h"
#endif
#include "esp_timer.h"
#include "esphome/core/log.h"
#include "foxess_certificates.h"  // GENERATED LOCALLY; contains private key; do not commit.

namespace esphome::foxess_gateway {
namespace {
static const char *const TAG = "foxess_tls";
static constexpr int TLS_CIPHERS[] = {
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
    0,
};
constexpr int64_t HANDSHAKE_TIMEOUT_US = 15000000;
constexpr int64_t WRITE_TIMEOUT_US = 15000000;
}  // namespace

void FoxessTlsServer::configure(const std::string &address, uint16_t port, uint8_t max_connections, int listen_backlog) {
  this->address_ = address;
  this->port_ = port;
  this->max_connections_ = max_connections;
  this->listen_backlog_ = listen_backlog;
}

bool FoxessTlsServer::configure_tls() {
  mbedtls_ssl_config_init(&ssl_config_);
  mbedtls_x509_crt_init(&cert_);
  mbedtls_pk_init(&key_);
  mbedtls_entropy_init(&entropy_);
  mbedtls_ctr_drbg_init(&rng_);

  constexpr char personalization[] = "foxess_local_gateway";
  int ret = mbedtls_ctr_drbg_seed(&rng_, mbedtls_entropy_func, &entropy_,
                                 reinterpret_cast<const unsigned char *>(personalization),
                                 sizeof(personalization) - 1);
  if (ret != 0) { ESP_LOGE(TAG, "RNG initialization failed: -0x%04X", -ret); return false; }
  ret = mbedtls_x509_crt_parse(&cert_, reinterpret_cast<const unsigned char *>(FOXESS_CERT_PEM),
                               sizeof(FOXESS_CERT_PEM));
  if (ret != 0) { ESP_LOGE(TAG, "Certificate parse failed: -0x%04X", -ret); return false; }
  ret = mbedtls_pk_parse_key(&key_, reinterpret_cast<const unsigned char *>(FOXESS_KEY_PEM),
                             sizeof(FOXESS_KEY_PEM), nullptr, 0,
                             mbedtls_ctr_drbg_random, &rng_);
  if (ret != 0) { ESP_LOGE(TAG, "Private-key parse failed: -0x%04X", -ret); return false; }
  ret = mbedtls_ssl_config_defaults(&ssl_config_, MBEDTLS_SSL_IS_SERVER,
                                    MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (ret != 0) { ESP_LOGE(TAG, "TLS configuration failed: -0x%04X", -ret); return false; }
  mbedtls_ssl_conf_min_tls_version(&ssl_config_, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(&ssl_config_, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_ciphersuites(&ssl_config_, TLS_CIPHERS);
  mbedtls_ssl_conf_authmode(&ssl_config_, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_rng(&ssl_config_, mbedtls_ctr_drbg_random, &rng_);
  ret = mbedtls_ssl_conf_own_cert(&ssl_config_, &cert_, &key_);
  if (ret != 0) { ESP_LOGE(TAG, "TLS certificate configuration failed: -0x%04X", -ret); return false; }
  return true;
}

bool FoxessTlsServer::start() {
  if (this->is_ready()) return true;
  if (tls_failed_) return false;
  if (!tls_configured_) {
    if (!configure_tls()) { tls_failed_ = true; return false; }
    tls_configured_ = true;
  }
  int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) { ESP_LOGE(TAG, "TCP socket failed: errno %d", errno); return false; }
  int enabled = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port_);
  if (inet_pton(AF_INET, address_.c_str(), &address.sin_addr) != 1 ||
      bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
      listen(fd, listen_backlog_) != 0) {
    ESP_LOGE(TAG, "Cannot bind/listen on %s:%u: errno %d", address_.c_str(), port_, errno);
    close(fd);
    return false;
  }
  listen_fd_ = fd;
  if (xTaskCreate(&FoxessTlsServer::listener_entry, "foxess_accept", 4096,
                  this, 4, &listener_) != pdPASS) {
    ESP_LOGE(TAG, "Cannot create TLS accept task");
    close(fd);
    listen_fd_ = -1;
    return false;
  }
  ESP_LOGI(TAG, "TLS 1.2 listening on %s:%u (max %u sessions, backlog %d)",
           address_.c_str(), port_, max_connections_, listen_backlog_);
  return true;
}

void FoxessTlsServer::listener_entry(void *arg) {
  static_cast<FoxessTlsServer *>(arg)->listen_task();
  vTaskDelete(nullptr);
}

void FoxessTlsServer::listen_task() {
  while (true) {
    sockaddr_in peer{};
    socklen_t peer_len = sizeof(peer);
    int client = accept(listen_fd_, reinterpret_cast<sockaddr *>(&peer), &peer_len);
    if (client < 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
    if (active_connections_.load() >= max_connections_) {
      ESP_LOGW(TAG, "Rejecting TLS connection: session limit reached");
      close(client);
      continue;
    }
    if (!configure_tcp_keepalive([client](int level, int option, const int *value, size_t size) {
          return setsockopt(client, level, option, value, size);
        })) {
      // Do not admit sockets that can occupy a slot indefinitely when a peer vanishes.
      ESP_LOGW(TAG, "Cannot configure TCP keepalive: errno %d", errno);
      close(client);
      continue;
    }
    // Non-blocking-like timeouts for handshake I/O; worker enforces deadline.
    timeval timeout{1, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    auto *ctx = new (std::nothrow) ClientTask{this, client};
    if (!ctx) { close(client); continue; }
    active_connections_.fetch_add(1);
    if (xTaskCreate(&FoxessTlsServer::client_entry, "foxess_tls_client", 16384,
                    ctx, 4, nullptr) != pdPASS) {
      ESP_LOGE(TAG, "Cannot start TLS client task");
      active_connections_.fetch_sub(1);
      close(client);
      delete ctx;
    }
  }
}

void FoxessTlsServer::client_entry(void *arg) {
  std::unique_ptr<ClientTask> context(static_cast<ClientTask *>(arg));
  context->owner->client_task(context->socket);
  context->owner->active_connections_.fetch_sub(1);
  context.reset();  // vTaskDelete does not unwind C++ automatic objects.
  vTaskDelete(nullptr);
}

int FoxessTlsServer::send_cb(void *ctx, const unsigned char *buf, size_t len) {
  const int fd = *static_cast<int *>(ctx);
  int written = send(fd, buf, len, 0);
  if (written >= 0) return written;
  if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return MBEDTLS_ERR_SSL_WANT_WRITE;
  return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

int FoxessTlsServer::recv_cb(void *ctx, unsigned char *buf, size_t len) {
  const int fd = *static_cast<int *>(ctx);
  int read_bytes = recv(fd, buf, len, 0);
  if (read_bytes >= 0) return read_bytes;
  if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return MBEDTLS_ERR_SSL_WANT_READ;
  return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

void FoxessTlsServer::client_task(int fd) {
  const uint32_t heap_before = static_cast<uint32_t>(esp_get_free_heap_size());
  const int64_t handshake_started = esp_timer_get_time();
  const uint32_t concurrent = current_handshakes.fetch_add(1) + 1;
  uint32_t peak = peak_concurrent_handshakes.load();
  while (concurrent > peak && !peak_concurrent_handshakes.compare_exchange_weak(peak, concurrent)) {}
  mbedtls_ssl_context ssl;
  mbedtls_ssl_init(&ssl);
  int ret = mbedtls_ssl_setup(&ssl, &ssl_config_);
  if (ret != 0) {
    ESP_LOGE(TAG, "TLS setup failed: -0x%04X (heap=%u)", -ret, static_cast<unsigned>(esp_get_free_heap_size()));
    mbedtls_ssl_free(&ssl);
    close(fd);
    current_handshakes.fetch_sub(1);
    failed_handshakes.fetch_add(1);
    return;
  }
  mbedtls_ssl_set_bio(&ssl, &fd, send_cb, recv_cb, nullptr);
  const int64_t deadline = esp_timer_get_time() + HANDSHAKE_TIMEOUT_US;
  while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
    if ((ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) &&
        esp_timer_get_time() < deadline) continue;
    ESP_LOGW(TAG, "TLS handshake failed: -0x%04X (heap=%u)", -ret, static_cast<unsigned>(esp_get_free_heap_size()));
    mbedtls_ssl_free(&ssl);
    close(fd);
    current_handshakes.fetch_sub(1);
    failed_handshakes.fetch_add(1);
    return;
  }
  const uint32_t heap_after = esp_get_free_heap_size();
  current_handshakes.fetch_sub(1);
  ESP_LOGI(TAG, "FoxESS TLS client connected; cipher: %s (duration_ms=%lu, heap_before=%u, heap_after=%u)",
           mbedtls_ssl_get_ciphersuite(&ssl),
           static_cast<unsigned long>((esp_timer_get_time() - handshake_started) / 1000),
           static_cast<unsigned>(heap_before), static_cast<unsigned>(heap_after));
  successful_handshakes.fetch_add(1);
  const uint32_t session_id = next_session_.fetch_add(1);
  SessionMode mode = SessionMode::LOCAL;
#ifdef USE_FOXESS_CLOUD_RELAY
  uint32_t requested = request_.get();
#endif
  std::unique_ptr<FoxessSession> session(new (std::nothrow) FoxessSession(session_id,
    [&](const uint8_t *data, size_t length) {
      const int64_t deadline = esp_timer_get_time() + WRITE_TIMEOUT_US;
      size_t sent = 0;
      while (sent < length && esp_timer_get_time() < deadline) {
        int result = mbedtls_ssl_write(&ssl, data + sent, length - sent);
        if (result > 0) { sent += result; continue; }
        if (result != MBEDTLS_ERR_SSL_WANT_READ && result != MBEDTLS_ERR_SSL_WANT_WRITE) return false;
#ifdef USE_FOXESS_CLOUD_RELAY
        const auto latest = request_.get();
        if (latest != requested && RelayRequest::enabled(latest)) return false;
#endif
        vTaskDelay(1);
      }
      return sent == length;
    },
    [&](const FoxessEvent &event) {
      if (event.type == EventType::REGISTERED) {
        registrations.fetch_add(1);
        if (session_table_) session_table_->register_session(session_id, event.inverter.serial, mode);
      }
      if (events_) events_->push(event);
    }));
  auto close_inverter = [&] {
    if (session) {
      session->disconnect(esp_timer_get_time() / 1000);
      if (session_table_) session_table_->unregister_session(session_id);
    }
    mbedtls_ssl_free(&ssl);
    shutdown(fd, SHUT_RDWR);
    close(fd);
  };
  if (!session) {
    ESP_LOGE(TAG, "Insufficient heap for protocol session");
    close_inverter();
    return;
  }
#ifdef USE_FOXESS_CLOUD_RELAY
  if (RelayRequest::enabled(requested)) {
    const auto outcome = try_relay(fd, ssl, *session, session_id, requested, mode);
    if (outcome == RelayOutcome::CLOSED || request_.get() != requested) {
      close_inverter();
      return;
    }
    mode = SessionMode::FALLBACK;
    relay_stats.fallback.fetch_add(1);
  }
  RelayRetry retry(esp_timer_get_time(), esp_random() % 30000001U);
  // Keep the existing handshake settings. Local application reads wake
  // frequently enough to observe Home Assistant commands and fallback retries.
  timeval relay_poll{0, 100000};
  if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &relay_poll, sizeof(relay_poll)) != 0 ||
      setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &relay_poll, sizeof(relay_poll)) != 0) {
    ESP_LOGW(TAG, "Cannot set switched local I/O timeout: errno %d", errno);
    close_inverter();
    return;
  }
#else
  session->set_frame_observer([session_id](FrameView frame) {
    ESP_LOGD(TAG, "Session %u family=%02X func=%02X payload=%u", static_cast<unsigned>(session_id), frame.family(), frame.function(), static_cast<unsigned>(frame.payload_size()));
  });
#endif
  ESP_LOGI(TAG, "TLS session %u connected", static_cast<unsigned>(session_id));
  uint8_t plaintext[512];
  int64_t last_plaintext_us = esp_timer_get_time();
  while (true) {
#ifdef USE_FOXESS_CLOUD_RELAY
    if (local_reconnect(session_id, requested, mode, retry)) break;
#endif
    ret = mbedtls_ssl_read(&ssl, plaintext, sizeof(plaintext));
    if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
      auto before_frames = session->parser().frames;
      auto before_crc = session->parser().crc_errors;
      auto before_malformed = session->parser().malformed;
      bool ok = session->on_idle(esp_timer_get_time() / 1000);
      decoded_frames.fetch_add(session->parser().frames - before_frames);
      crc_failures.fetch_add(session->parser().crc_errors - before_crc);
      malformed_frames.fetch_add(session->parser().malformed - before_malformed);
      if (!ok) break;
      if (idle_timeout_s_ && esp_timer_get_time() - last_plaintext_us >= int64_t(idle_timeout_s_) * 1000000) {
        ESP_LOGW(TAG, "TLS client idle timeout; closing session");
        break;
      }
      continue;
    }
    if (ret <= 0) break;
#ifdef USE_FOXESS_CLOUD_RELAY
    if (local_reconnect(session_id, requested, mode, retry)) break;
#endif
    last_plaintext_us = esp_timer_get_time();
    auto before_frames = session->parser().frames;
    auto before_crc = session->parser().crc_errors;
    auto before_malformed = session->parser().malformed;
    bool ok = session->on_data(plaintext, ret, esp_timer_get_time() / 1000);
    decoded_frames.fetch_add(session->parser().frames - before_frames);
    crc_failures.fetch_add(session->parser().crc_errors - before_crc);
    malformed_frames.fetch_add(session->parser().malformed - before_malformed);
#ifndef USE_FOXESS_CLOUD_RELAY
    if (session->parser().crc_errors != before_crc) ESP_LOGD(TAG, "Session %u CRC failure", static_cast<unsigned>(session_id));
#endif
    if (!ok) { ESP_LOGW(TAG, "Bootstrap write failed/timed out"); break; }
  }
  ESP_LOGI(TAG, "TLS session %u disconnected (ret=%d)", static_cast<unsigned>(session_id), ret);
  close_inverter();
}

}  // namespace esphome::foxess_gateway
