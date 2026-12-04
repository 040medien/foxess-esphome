#include "esphome/core/defines.h"

#ifdef USE_FOXESS_CLOUD_RELAY
#include "foxess_tls_server.h"
#include "foxess_cloud_tls.h"
#include "foxess_session.h"
#include "foxess_tcp_keepalive.h"

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <memory>
#include <new>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esphome/core/log.h"
#include "lwip/sockets.h"

namespace esphome::foxess_gateway {
namespace {
constexpr char TAG[] = "foxess_cloud";
constexpr char UPSTREAM[] = "8.209.116.72";
constexpr uint16_t PORT = 14431;
constexpr int64_t SETUP_TIMEOUT_US = 5000000;
constexpr int64_t POLL_US = 100000;

uint32_t station_address(char *name = nullptr) {
  auto *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t info{};
  wifi_ap_record_t ap{};
  if (!station || !esp_netif_is_netif_up(station) || esp_wifi_sta_get_ap_info(&ap) != ESP_OK ||
      esp_netif_get_ip_info(station, &info) != ESP_OK ||
      (name && esp_netif_get_netif_impl_name(station, name) != ESP_OK)) return 0;
  return info.ip.addr;
}

struct CloudConnection {
  int fd{-1};
  ~CloudConnection() { if (fd >= 0) close(fd); }
};

struct SocketReady {
  fd_set reads, writes;
  int highest{-1};
  SocketReady() { FD_ZERO(&reads); FD_ZERO(&writes); }
  void add(int fd, RelayPump::Interests interests) {
    if (interests.read) FD_SET(fd, &reads);
    if (interests.write) FD_SET(fd, &writes);
    highest = std::max(highest, fd);
  }
  bool wait(int64_t us) {
    timeval timeout{0, static_cast<int>(us)};
    const int result = select(highest + 1, &reads, &writes, nullptr, &timeout);
    if (result >= 0) return true;
    FD_ZERO(&reads);
    FD_ZERO(&writes);
    return errno == EINTR;
  }
};

}  // namespace

FoxessTlsServer::RelayOutcome FoxessTlsServer::try_relay(int fd, mbedtls_ssl_context &inverter, FoxessSession &session,
                                                       uint32_t session_id, uint32_t requested, SessionMode &mode) {
  auto fail = [&](std::atomic<uint32_t> &counter, const char *reason) {
    counter.fetch_add(1);
    ESP_LOGW(TAG, "Session %u upstream %s", static_cast<unsigned>(session_id), reason);
    return RelayOutcome::FALLBACK;
  };
  if (request_.get() != requested) return RelayOutcome::CLOSED;
  const int64_t deadline = esp_timer_get_time() + SETUP_TIMEOUT_US;
  ifreq interface{};
  const auto address = station_address(interface.ifr_name);
  if (!address) return fail(relay_stats.route, "STA unavailable");
  CloudConnection cloud;
  cloud.fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (cloud.fd < 0) return fail(relay_stats.allocation, "socket unavailable");
  if (setsockopt(cloud.fd, SOL_SOCKET, SO_BINDTODEVICE, &interface, sizeof(interface)) != 0)
    return fail(relay_stats.bind, "STA bind failed");
  if (!configure_tcp_keepalive([&](int level, int option, const int *value, size_t size) {
        return setsockopt(cloud.fd, level, option, value, size);
      }) || fcntl(cloud.fd, F_SETFL, O_NONBLOCK) < 0) return fail(relay_stats.tcp, "socket setup failed");

  auto await = [&](bool write) {
    while (request_.get() == requested) {
      const auto remaining = deadline - esp_timer_get_time();
      if (remaining <= 0) break;
      SocketReady ready;
      ready.add(cloud.fd, {!write, write});
      if (!ready.wait(std::min(POLL_US, remaining))) break;
      if (write ? FD_ISSET(cloud.fd, &ready.writes) : FD_ISSET(cloud.fd, &ready.reads))
        return request_.get() == requested && esp_timer_get_time() < deadline;
    }
    return false;
  };

  sockaddr_in target{};
  target.sin_family = AF_INET;
  target.sin_port = htons(PORT);
  inet_pton(AF_INET, UPSTREAM, &target.sin_addr);
  if (connect(cloud.fd, reinterpret_cast<sockaddr *>(&target), sizeof(target)) < 0) {
    int error = errno;
    if (error != EINPROGRESS) return fail(relay_stats.tcp, "TCP connect failed");
    if (!await(true)) {
      if (request_.get() != requested) return RelayOutcome::CLOSED;
      return fail(relay_stats.tcp, "TCP readiness failed");
    }
    socklen_t size = sizeof(error);
    if (getsockopt(cloud.fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0)
      return fail(relay_stats.tcp, "TCP connect failed");
  }

  PinnedCloudTls tls;
  if (!tls.setup([](void *, unsigned char *data, size_t size) {
        esp_fill_random(data, size);
        return 0;
      }, nullptr, &cloud.fd, send_cb, recv_cb))
    return fail(relay_stats.tls, "TLS setup failed");

  using Handshake = PinnedCloudTls::Handshake;
  while (!tls.stream()) {
    if (request_.get() != requested) return RelayOutcome::CLOSED;
    if (esp_timer_get_time() >= deadline) return fail(relay_stats.tls, "TLS setup timed out");
    const auto result = tls.handshake(current_pin_, next_pin_);
    if (result == Handshake::VERIFIED) break;
    if (result == Handshake::MISSING_CERT) return fail(relay_stats.missing_cert, "certificate missing");
    if (result == Handshake::PIN_MISMATCH) return fail(relay_stats.pin, "certificate pin mismatch");
    if (result == Handshake::TLS_ERROR) return fail(relay_stats.tls, "TLS negotiation failed");
    if (!await(result == Handshake::WANT_WRITE) && request_.get() == requested)
      return fail(relay_stats.tls, "TLS readiness failed");
  }
  if (station_address() != address) return fail(relay_stats.route, "STA changed during setup");

  std::unique_ptr<RelayPump> pump(new (std::nothrow) RelayPump);
  if (!pump) return fail(relay_stats.allocation, "relay buffers unavailable");
  if (esp_timer_get_time() >= deadline) return fail(relay_stats.tls, "TLS verification timed out");
  if (request_.get() != requested) return RelayOutcome::CLOSED;
  // This is the last operation that can fall back. The inverter has not been read.
  if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) return fail(relay_stats.tcp, "downstream socket setup failed");
  mode = SessionMode::RELAY;
  session.set_relay_observer();
  relay_stats.verified.fetch_add(1);
  ESP_LOGI(TAG, "Session %u relaying", static_cast<unsigned>(session_id));

  TlsRelayStream local_stream(inverter), cloud_stream(*tls.stream());
  int64_t last_plaintext = esp_timer_get_time();
  int64_t next_station_check = last_plaintext;
  size_t session_peak = 0;
  unsigned consecutive_progress = 0;
  while (request_.get() == requested) {
    const auto now = esp_timer_get_time();
    if (now >= next_station_check) {
      if (station_address() != address) {
        relay_stats.route.fetch_add(1);
        ESP_LOGI(TAG, "Session %u STA lost or changed", static_cast<unsigned>(session_id));
        break;
      }
      next_station_check = now + POLL_US;
    }
    if (request_.get() != requested) break;
    const auto result = pump->step(local_stream, cloud_stream, now, [&](const uint8_t *data, size_t size) {
      const auto &parser = session.parser();
      const auto frames = parser.frames, crc = parser.crc_errors, malformed = parser.malformed;
      session.on_data(data, size, now / 1000);
      decoded_frames.fetch_add(parser.frames - frames);
      crc_failures.fetch_add(parser.crc_errors - crc);
      malformed_frames.fetch_add(parser.malformed - malformed);
    });
    if (pump->peak() > session_peak) {
      session_peak = pump->peak();
      auto peak = relay_stats.peak_bytes.load();
      while (session_peak > peak && !relay_stats.peak_bytes.compare_exchange_weak(peak, session_peak)) {}
    }
    if (result == RelayPump::Result::STALLED) {
      relay_stats.stall.fetch_add(1);
      ESP_LOGW(TAG, "Session %u forwarding timed out", static_cast<unsigned>(session_id));
      break;
    }
    if (result == RelayPump::Result::END) break;
    if (result == RelayPump::Result::PROGRESS) {
      last_plaintext = now;
      // Ack/firmware bursts can keep both sockets ready. Give the main loop
      // time to publish telemetry and receive a switch command during a burst.
      if (++consecutive_progress == 8) {
        vTaskDelay(1);
        consecutive_progress = 0;
      }
      continue;
    }
    consecutive_progress = 0;
    const auto &parser = session.parser();
    const auto frames = parser.frames, crc = parser.crc_errors, malformed = parser.malformed;
    session.on_idle(now / 1000);
    decoded_frames.fetch_add(parser.frames - frames);
    crc_failures.fetch_add(parser.crc_errors - crc);
    malformed_frames.fetch_add(parser.malformed - malformed);
    if (idle_timeout_s_ && !pump->pending() && now - last_plaintext >= int64_t(idle_timeout_s_) * 1000000) break;
    SocketReady ready;
    ready.add(fd, pump->inverter_interests());
    ready.add(cloud.fd, pump->cloud_interests());
    if (!ready.wait(POLL_US)) break;
    local_stream.set_ready(FD_ISSET(fd, &ready.reads), FD_ISSET(fd, &ready.writes));
    cloud_stream.set_ready(FD_ISSET(cloud.fd, &ready.reads), FD_ISSET(cloud.fd, &ready.writes));
  }
  ESP_LOGD(TAG, "Session %u relay ended, peak buffer=%u stack headroom=%u",
           static_cast<unsigned>(session_id), static_cast<unsigned>(pump->peak()),
           static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  return RelayOutcome::CLOSED;
}

bool FoxessTlsServer::local_reconnect(uint32_t session_id, uint32_t &requested, SessionMode &mode, RelayRetry &retry) {
  const auto latest = request_.get();
  if (latest != requested) {
    requested = latest;
    if (RelayRequest::enabled(latest)) return true;
    mode = SessionMode::LOCAL;
    if (session_table_) session_table_->set_mode(session_id, mode);
  }
  if (mode != SessionMode::FALLBACK) return false;
  const auto now = esp_timer_get_time();
  if (!retry.due(now)) return false;
  return retry.reconnect(now, station_address() != 0, esp_random() % 30000001U);
}

}  // namespace esphome::foxess_gateway
#endif
