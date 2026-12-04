#pragma once

#include <cstdint>
#include <atomic>
#include "esp_event.h"
#include <string>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace esphome::foxess_gateway {

class FoxessDnsServer {
 public:
  void configure(const std::string &address, const std::vector<std::string> &domains);
  bool start();
  bool is_ready() const { return ready_; }
  void maintain();

 private:
  static void run_task(void *parameter);
  void serve();
  bool configure_dhcp_dns();
  static void ap_event(void *arg, esp_event_base_t base, int32_t id, void *data);
  std::string address_;
  std::vector<std::string> domains_;
  uint8_t ip_bytes_[4]{};
  int udp_fd_{-1};
  bool ready_{false};
  TaskHandle_t task_{nullptr};
  std::atomic<bool> dhcp_refresh_pending_{false};
  esp_event_handler_instance_t handler_{nullptr};
};

}  // namespace esphome::foxess_gateway
