#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include "foxess_event_queue.h"
#ifdef USE_FOXESS_CLOUD_RELAY
#include "foxess_relay.h"
#endif

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

namespace esphome::foxess_gateway {

class FoxessTlsServer {
 public:
  void configure(const std::string &address, uint16_t port, uint8_t max_connections, int listen_backlog);
  void set_event_queue(FoxessEventQueue *queue) { events_ = queue; }
  void set_session_table(LiveSessionTable *table) { session_table_ = table; }
  void set_idle_timeout(uint32_t seconds) { idle_timeout_s_ = seconds; }
  unsigned active_connections() const { return active_connections_.load(); }
  std::atomic<uint32_t> decoded_frames{0}, crc_failures{0}, registrations{0};
  std::atomic<uint32_t> malformed_frames{0};
  std::atomic<uint32_t> successful_handshakes{0}, failed_handshakes{0};
  std::atomic<uint32_t> current_handshakes{0}, peak_concurrent_handshakes{0};
#ifdef USE_FOXESS_CLOUD_RELAY
  void configure_relay(const std::string &current, const std::string &next) {
    current_pin_ = current;
    next_pin_ = next;
    request_.set(true);
  }
  void set_relay_requested(bool enabled) { request_.set(enabled); }
  struct RelayStats {
    std::atomic<uint32_t> verified{0}, route{0}, bind{0}, tcp{0}, tls{0}, missing_cert{0}, pin{0};
    std::atomic<uint32_t> fallback{0}, allocation{0}, stall{0}, peak_bytes{0};
  } relay_stats;
#endif
  bool start();
  bool is_ready() const { return listen_fd_ >= 0; }

 private:
  struct ClientTask {
    FoxessTlsServer *owner;
    int socket;
  };
  static void listener_entry(void *arg);
  static void client_entry(void *arg);
  static int send_cb(void *ctx, const unsigned char *buf, size_t len);
  static int recv_cb(void *ctx, unsigned char *buf, size_t len);
  void listen_task();
  void client_task(int fd);
  bool configure_tls();

#ifdef USE_FOXESS_CLOUD_RELAY
  enum class RelayOutcome { FALLBACK, CLOSED };
  RelayOutcome try_relay(int fd, mbedtls_ssl_context &inverter, class FoxessSession &session,
                         uint32_t session_id, uint32_t requested, SessionMode &mode);
  bool local_reconnect(uint32_t session_id, uint32_t &requested, SessionMode &mode, RelayRetry &retry);
  RelayRequest request_;
  std::string current_pin_, next_pin_;
#endif
  FoxessEventQueue *events_{nullptr};
  LiveSessionTable *session_table_{nullptr};
  uint32_t idle_timeout_s_{0};  // Disabled: nighttime idle is not telemetry staleness.
  std::atomic<uint32_t> next_session_{1};
  std::string address_;
  uint16_t port_{14431};
  uint8_t max_connections_{2};
  int listen_backlog_{2};
  int listen_fd_{-1};
  std::atomic<unsigned> active_connections_{0};
  TaskHandle_t listener_{nullptr};
  bool tls_configured_{false};
  bool tls_failed_{false};
  mbedtls_ssl_config ssl_config_{};
  mbedtls_x509_crt cert_{};
  mbedtls_pk_context key_{};
  mbedtls_entropy_context entropy_{};
  mbedtls_ctr_drbg_context rng_{};
};

}  // namespace esphome::foxess_gateway
