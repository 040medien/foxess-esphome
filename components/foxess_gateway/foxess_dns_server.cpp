#include "foxess_dns_server.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

#include "esp_netif.h"
#include "esp_wifi.h"
#include "esphome/core/log.h"
#include "foxess_dns_packet.h"

namespace esphome::foxess_gateway {
namespace {
static const char *const TAG = "foxess_dns";
}  // namespace

void FoxessDnsServer::configure(const std::string &address, const std::vector<std::string> &domains) {
  address_ = address;
  domains_ = domains;
  // AP may restart when STA reconnects. ESPHome then resets DHCP options.
  if (handler_ == nullptr) {
    esp_err_t err = esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_AP_START,
                                                         &FoxessDnsServer::ap_event, this, &handler_);
    if (err != ESP_OK) ESP_LOGW(TAG, "AP event registration failed: %s", esp_err_to_name(err));
  }
  struct in_addr raw{};
  if (inet_pton(AF_INET, address.c_str(), &raw) == 1)
    std::memcpy(ip_bytes_, &raw.s_addr, sizeof(ip_bytes_));
}

void FoxessDnsServer::ap_event(void *arg, esp_event_base_t, int32_t, void *) {
  static_cast<FoxessDnsServer *>(arg)->dhcp_refresh_pending_.store(true);
}

void FoxessDnsServer::maintain() {
  if (dhcp_refresh_pending_.exchange(false) && !configure_dhcp_dns())
    dhcp_refresh_pending_.store(true);
}

bool FoxessDnsServer::configure_dhcp_dns() {
  // ESPHome 2026.11 only sets DHCP option 6 for `ap_mode: wisp` itself.
  // We intentionally use `always_on` (no NAT), and advertise the local DNS manually.
  esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (ap == nullptr) return false;
  esp_netif_ip_info_t ip{};
  if (esp_netif_get_ip_info(ap, &ip) != ESP_OK) return false;
  struct in_addr target{};
  if (inet_pton(AF_INET, address_.c_str(), &target) != 1 || ip.ip.addr != target.s_addr) {
    ESP_LOGE(TAG, "Configured DNS IP %s does not match SoftAP IP", address_.c_str());
    return false;
  }

  // Stop briefly to change DHCP options. Clients must reconnect/renew to get the new DNS.
  esp_err_t err = esp_netif_dhcps_stop(ap);
  if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
    ESP_LOGW(TAG, "Cannot stop DHCP: %s", esp_err_to_name(err));
    return false;
  }
  esp_netif_dns_info_t dns{};
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = target.s_addr;
  err = esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, &dns);
  if (err != ESP_OK) ESP_LOGW(TAG, "esp_netif_set_dns_info: %s", esp_err_to_name(err));
  uint8_t dns_offer = 1;
  err = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                              &dns_offer, sizeof(dns_offer));
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Cannot configure DHCP DNS offer: %s", esp_err_to_name(err));
    esp_netif_dhcps_start(ap);
    return false;
  }
  err = esp_netif_dhcps_start(ap);
  if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_IF_NOT_READY) {
    ESP_LOGE(TAG, "Cannot restart DHCP: %s", esp_err_to_name(err));
    return false;
  }
  ESP_LOGI(TAG, "SoftAP DHCP now advertises DNS %s", address_.c_str());
  return true;
}

bool FoxessDnsServer::start() {
  if (ready_) return true;
  if (address_.empty() || domains_.empty()) return false;
  if (!configure_dhcp_dns()) return false;
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) {
    ESP_LOGE(TAG, "Cannot create DNS socket: errno %d", errno);
    return false;
  }
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(53);
  inet_pton(AF_INET, address_.c_str(), &addr.sin_addr);
  if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
    ESP_LOGE(TAG, "Cannot bind DNS socket to %s:53: errno %d", address_.c_str(), errno);
    close(fd);
    return false;
  }
  udp_fd_ = fd;
  if (xTaskCreate(&FoxessDnsServer::run_task, "foxess_dns", 4096, this, 3, &task_) != pdPASS) {
    ESP_LOGE(TAG, "Cannot create DNS task");
    close(fd);
    udp_fd_ = -1;
    return false;
  }
  ready_ = true;
  dhcp_refresh_pending_.store(false);
  ESP_LOGI(TAG, "DNS listening on %s:53", address_.c_str());
  return true;
}

void FoxessDnsServer::run_task(void *param) {
  static_cast<FoxessDnsServer *>(param)->serve();
  vTaskDelete(nullptr);
}

void FoxessDnsServer::serve() {
  uint8_t request[512];
  uint8_t reply[512];
  while (true) {
    sockaddr_in client{};
    socklen_t len = sizeof(client);
    const ssize_t n = recvfrom(udp_fd_, request, sizeof(request), 0,
                               reinterpret_cast<sockaddr *>(&client), &len);
    if (n <= 0) continue;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
    FoxessDnsPacket::Question question;
    const size_t size = FoxessDnsPacket::respond(request, static_cast<size_t>(n),
                                                 reply, sizeof(reply), domains_, ip_bytes_, &question);
    if (size != 0) {
      char client_ip[INET_ADDRSTRLEN];
      const char *source = inet_ntop(AF_INET, &client.sin_addr, client_ip, sizeof(client_ip));
      ESP_LOGD(TAG, "DNS query from %s: %s type=%u result=%s",
               source != nullptr ? source : "?", question.hostname.c_str(),
               static_cast<unsigned>(question.type), question.result);
    }
#else
    const size_t size = FoxessDnsPacket::respond(request, static_cast<size_t>(n),
                                                 reply, sizeof(reply), domains_, ip_bytes_);
#endif
    if (size != 0) sendto(udp_fd_, reply, size, 0, reinterpret_cast<sockaddr *>(&client), len);
  }
}

}  // namespace esphome::foxess_gateway
