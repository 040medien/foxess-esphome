#include "foxess_gateway.h"

#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_heap_caps.h"

namespace esphome::foxess_gateway {

static const char *const TAG = "foxess_gateway";

#ifdef USE_FOXESS_CLOUD_RELAY
void FoxessRelaySwitch::write_state(bool state) {
  gateway_->set_relay_requested(state);
  publish_state(state);
}
#endif

void FoxessGateway::setup() {
  ESP_LOGI(TAG, "Starting FoxESS local gateway");
  this->tls_.set_event_queue(&events_);
  this->tls_.set_session_table(&this->live_sessions_);
  this->tls_.configure(this->address_, this->port_, this->max_connections_, this->listen_backlog_);
  if (this->dns_enabled_) this->dns_.configure(this->address_, this->dns_domains_);
  // AP address can appear after our setup() call. Retry both listeners in loop().
#ifdef USE_FOXESS_ACTIVITY_LED
  activity_led_.start();
#endif
#ifdef USE_FOXESS_CLOUD_RELAY
  relay_switch_->publish_state(true);
#endif
  this->loop();
}

void FoxessGateway::loop() {
  const uint32_t now = millis();
#ifdef USE_FOXESS_ACTIVITY_LED
  activity_led_.update(now, tls_.decoded_frames.load(),
                       tls_.crc_failures.load() + tls_.malformed_frames.load());
#endif
  // Reconcile liveness only when the table's generation changes (no per-loop
  // map copy). The authoritative live-session set comes from TLS workers,
  // not the lossy event queue.
  const size_t gen = live_sessions_.generation();
  if (gen != reconciled_generation_) {
    registry_.reconcile_sessions(live_sessions_.snapshot());
    reconciled_generation_ = gen;
  }
  FoxessEvent event;
  for (size_t i = 0; i < FoxessEventQueue::CAPACITY && events_.pop(event); ++i) {
    if (!registry_.apply(event)) continue;
#ifdef USE_FOXESS_CLOUD_RELAY
    // Keep inverter data out of routine logs on relay-capable gateways.
    if (event.type == EventType::REGISTERED || event.type == EventType::READY ||
        event.type == EventType::DISCONNECTED)
      ESP_LOGD(TAG, "Session %u event %u", static_cast<unsigned>(event.session_id), static_cast<unsigned>(event.type));
#else
    const auto &inv = event.inverter;
    switch (event.type) {
      case EventType::REGISTERED:
        ESP_LOGI(TAG, "Session %u registered: %s", static_cast<unsigned>(event.session_id), inv.serial.c_str()); break;
      case EventType::READY:
        ESP_LOGI(TAG, "Session %u bootstrap complete", static_cast<unsigned>(event.session_id)); break;
      case EventType::METADATA:
        ESP_LOGI(TAG, "%s model=%s firmware=%s module=%s mesh=%s peer=%s", inv.serial.c_str(), inv.model.c_str(), inv.firmware.c_str(), inv.module.c_str(), inv.mesh_role.c_str(), inv.mesh_peer_serial.c_str()); break;
      case EventType::TELEMETRY:
        ESP_LOGI(TAG, "%s telemetry: AC=%ldW PV=%uW temperature=%.2fC", inv.serial.c_str(), static_cast<long>(inv.telemetry.ac_power_w), static_cast<unsigned>(inv.telemetry.pv_total_w), inv.telemetry.temperature_c); break;
      case EventType::FAULT:
        ESP_LOGW(TAG, "%s fault active=%s last=%s (%s)", inv.serial.c_str(), inv.telemetry.fault_active ? "yes" : "no", inv.last_fault_code.c_str(), inv.last_fault_message.c_str()); break;
      case EventType::DISCONNECTED:
        ESP_LOGI(TAG, "Session %u disconnected: %s", static_cast<unsigned>(event.session_id), inv.serial.c_str()); break;
    }
#endif
  }
  // Liveness is reconciled from the authoritative table only when generation
  // changes; ownership follows data events from live sessions. No per-loop
  // heap allocation.
  registry_.update_staleness(esp_timer_get_time() / 1000, uint64_t(telemetry_timeout_s_) * 1000);
  // Copy current diagnostics before publishing; no one-loop-old samples.
  entity_mgr_.set_active_connections(tls_.active_connections());
  entity_mgr_.set_total_registrations(static_cast<uint32_t>(tls_.registrations.load()));
  entity_mgr_.set_decoded_frames(static_cast<uint32_t>(tls_.decoded_frames.load()));
  entity_mgr_.set_crc_failures(static_cast<uint32_t>(tls_.crc_failures.load()));
  entity_mgr_.set_dropped_events(events_.dropped());
  entity_mgr_.set_free_heap(esp_get_free_heap_size());
  entity_mgr_.set_tls_ready(tls_.is_ready());
  entity_mgr_.set_dns_ready(dns_enabled_ && dns_.is_ready());
  const uint64_t now_ms = esp_timer_get_time() / 1000;
  entity_mgr_.update(registry_, now_ms);
#ifdef USE_FOXESS_MQTT_DISCOVERY
  mqtt_discovery_.update(registry_, now_ms);
#endif
  if (now - last_diagnostics_ms_ >= 60000) {
    last_diagnostics_ms_ = now;
    ESP_LOGD(TAG, "sessions=%u registrations=%u frames=%u crc_errors=%u dropped_events=%u heap=%u", tls_.active_connections(), static_cast<unsigned>(tls_.registrations.load()), static_cast<unsigned>(tls_.decoded_frames.load()), static_cast<unsigned>(tls_.crc_failures.load()), static_cast<unsigned>(events_.dropped()), static_cast<unsigned>(esp_get_free_heap_size()));
    const auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGD(TAG, "TLS memory: internal_free=%u internal_min=%u largest=%u handshakes=%u peak=%u success=%u failed=%u",
             static_cast<unsigned>(heap_caps_get_free_size(internal)),
             static_cast<unsigned>(heap_caps_get_minimum_free_size(internal)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(internal)),
             static_cast<unsigned>(tls_.current_handshakes.load()),
             static_cast<unsigned>(tls_.peak_concurrent_handshakes.load()),
             static_cast<unsigned>(tls_.successful_handshakes.load()),
             static_cast<unsigned>(tls_.failed_handshakes.load()));
#ifdef USE_FOXESS_CLOUD_RELAY
    const auto &relay = tls_.relay_stats;
    ESP_LOGD(TAG, "Relay verified=%u STA=%u bind=%u TCP=%u TLS=%u no_cert=%u pin=%u fallback=%u alloc=%u stall=%u peak_bytes=%u",
             static_cast<unsigned>(relay.verified.load()), static_cast<unsigned>(relay.route.load()),
             static_cast<unsigned>(relay.bind.load()), static_cast<unsigned>(relay.tcp.load()),
             static_cast<unsigned>(relay.tls.load()), static_cast<unsigned>(relay.missing_cert.load()),
             static_cast<unsigned>(relay.pin.load()), static_cast<unsigned>(relay.fallback.load()),
             static_cast<unsigned>(relay.allocation.load()), static_cast<unsigned>(relay.stall.load()),
             static_cast<unsigned>(relay.peak_bytes.load()));
#endif
  }
  if (this->last_retry_ms_ != 0 && now - this->last_retry_ms_ < 5000) return;
  this->last_retry_ms_ = now;
  if (!this->tls_.is_ready()) this->tls_.start();
  if (this->dns_enabled_) {
    if (!this->dns_.is_ready()) this->dns_.start();
    else this->dns_.maintain();  // Reapply DHCP DNS on AP restarts.
  }
}

void FoxessGateway::dump_config() {
  ESP_LOGCONFIG(TAG, "FoxESS Gateway:");
  ESP_LOGCONFIG(TAG, "  Bind IP: %s", this->address_.c_str());
  ESP_LOGCONFIG(TAG, "  TLS TCP port: %u", this->port_);
  ESP_LOGCONFIG(TAG, "  Maximum TLS sessions: %u", this->max_connections_);
  ESP_LOGCONFIG(TAG, "  DNS enabled: %s", this->dns_enabled_ ? "yes" : "no");
  for (const auto &domain : this->dns_domains_) {
    ESP_LOGCONFIG(TAG, "  DNS domain: %s", domain.c_str());
  }
  ESP_LOGCONFIG(TAG, "  Local bootstrap and M1/Q1 telemetry enabled; stale after %u seconds", static_cast<unsigned>(telemetry_timeout_s_));
}

}  // namespace esphome::foxess_gateway
