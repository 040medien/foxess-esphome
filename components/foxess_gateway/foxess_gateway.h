#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#ifdef USE_FOXESS_CLOUD_RELAY
#include "esphome/components/switch/switch.h"
#endif
#include "foxess_dns_server.h"
#include "foxess_entity_manager.h"
#include "foxess_tls_server.h"
#include "foxess_mqtt_discovery.h"

#ifdef USE_FOXESS_ACTIVITY_LED
#include "foxess_activity_led.h"
#endif

namespace esphome::foxess_gateway {

#ifdef USE_FOXESS_CLOUD_RELAY
class FoxessGateway;
class FoxessRelaySwitch : public switch_::Switch {
 public:
  void set_gateway(FoxessGateway *gateway) { gateway_ = gateway; }
 protected:
  void write_state(bool state) override;
  FoxessGateway *gateway_{nullptr};
};
#endif

class FoxessGateway : public Component {
 public:
  void set_listen_address(const std::string &address) { address_ = address; }
  void set_port(uint16_t port) { port_ = port; }
  void set_max_connections(uint8_t max_connections) { max_connections_ = max_connections; }
  void set_listen_backlog(int backlog) { listen_backlog_ = backlog; }
  void set_telemetry_timeout(uint32_t seconds) {
    telemetry_timeout_s_ = seconds;
    entity_mgr_.set_telemetry_timeout(seconds);
  }
  void set_idle_timeout(uint32_t seconds) { tls_.set_idle_timeout(seconds); }
  FoxessEntityManager &get_entity_manager() { return entity_mgr_; }
  const InverterRegistry &registry() const { return registry_; }
#ifdef USE_FOXESS_CLOUD_RELAY
  void configure_relay(const std::string &current, const std::string &next) { tls_.configure_relay(current, next); }
  void set_relay_switch(FoxessRelaySwitch *control) { relay_switch_ = control; }
  void set_relay_status(text_sensor::TextSensor *status) { entity_mgr_.set_relay_status(status); }
  void set_relay_requested(bool state) { tls_.set_relay_requested(state); }
#endif
  void set_dns_enabled(bool enabled) { dns_enabled_ = enabled; }
  void add_dns_domain(const std::string &domain) { dns_domains_.push_back(domain); }

#ifdef USE_FOXESS_MQTT_DISCOVERY
  FoxessMqttDiscovery &mqtt_discovery() { return mqtt_discovery_; }
#endif

#ifdef USE_FOXESS_ACTIVITY_LED
  void set_activity_led(light::LightState *led, uint32_t flash_ms) {
    activity_led_.configure(led, flash_ms);
  }
#endif

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  std::string address_{"8.209.116.72"};
  uint16_t port_{14431};
  uint8_t max_connections_{2};
  int listen_backlog_{2};
  bool dns_enabled_{true};
  std::vector<std::string> dns_domains_{};
#ifdef USE_FOXESS_CLOUD_RELAY
  FoxessRelaySwitch *relay_switch_{nullptr};
#endif
  FoxessDnsServer dns_{};
  FoxessTlsServer tls_{};
  FoxessEventQueue events_{};
  LiveSessionTable live_sessions_{};
  InverterRegistry registry_{};
  uint32_t telemetry_timeout_s_{300};
  uint32_t last_diagnostics_ms_{0};
  uint32_t last_retry_ms_{0};
  size_t reconciled_generation_{0};
  FoxessEntityManager entity_mgr_{};
#ifdef USE_FOXESS_ACTIVITY_LED
  FoxessActivityLed activity_led_{};
#endif
#ifdef USE_FOXESS_MQTT_DISCOVERY
  FoxessMqttDiscovery mqtt_discovery_{};
#endif
};

}  // namespace esphome::foxess_gateway
