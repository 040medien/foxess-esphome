#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/core/defines.h"
#include "foxess_event_queue.h"

namespace esphome {
namespace sensor { class Sensor; }
namespace binary_sensor { class BinarySensor; }
namespace text_sensor { class TextSensor; }
#ifdef USE_TIME
namespace time { class RealTimeClock; }
#endif
}

namespace esphome::foxess_gateway {

// Only configured entities consume ESPHome entity objects. The gateway owns
// the manager and calls update() on the main loop, after reconciling liveness.
struct InverterEntityConfig {
  std::string serial;
  sensor::Sensor *ac_power{nullptr};
  sensor::Sensor *export_power{nullptr};
  sensor::Sensor *ac_voltage_v{nullptr};
  sensor::Sensor *ac_current_a{nullptr};
  sensor::Sensor *ac_frequency_hz{nullptr};
  sensor::Sensor *pv_power{nullptr};
  sensor::Sensor *pv1_power{nullptr};
  sensor::Sensor *pv2_power{nullptr};
  sensor::Sensor *pv3_power{nullptr};
  sensor::Sensor *pv4_power{nullptr};
  sensor::Sensor *pv1_voltage{nullptr};
  sensor::Sensor *pv2_voltage{nullptr};
  sensor::Sensor *pv3_voltage{nullptr};
  sensor::Sensor *pv4_voltage{nullptr};
  sensor::Sensor *pv1_current{nullptr};
  sensor::Sensor *pv2_current{nullptr};
  sensor::Sensor *pv3_current{nullptr};
  sensor::Sensor *pv4_current{nullptr};
  sensor::Sensor *temperature_c{nullptr};
  sensor::Sensor *generation_kwh{nullptr};
  sensor::Sensor *export_total_kwh{nullptr};
  binary_sensor::BinarySensor *connected{nullptr};
  binary_sensor::BinarySensor *telemetry_fresh{nullptr};
  binary_sensor::BinarySensor *running{nullptr};
  binary_sensor::BinarySensor *fault_active{nullptr};
  text_sensor::TextSensor *model{nullptr};
  text_sensor::TextSensor *firmware{nullptr};
  text_sensor::TextSensor *module{nullptr};
  text_sensor::TextSensor *family{nullptr};
  text_sensor::TextSensor *operating_state{nullptr};
  text_sensor::TextSensor *mesh_role{nullptr};
  text_sensor::TextSensor *mesh_peer_serial{nullptr};
  text_sensor::TextSensor *last_fault_code{nullptr};
  text_sensor::TextSensor *last_fault_message{nullptr};
  text_sensor::TextSensor *last_fault_timestamp{nullptr};
  text_sensor::TextSensor *relay_mode{nullptr};
};

class FoxessEntityManager {
 public:
  static constexpr uint64_t DIAGNOSTIC_INTERVAL_MS = 10000;
  void set_sensor_field(const std::string &serial, const char *field, sensor::Sensor *target);
  void set_binary_sensor_field(const std::string &serial, const char *field, binary_sensor::BinarySensor *target);
  void set_text_sensor_field(const std::string &serial, const char *field, text_sensor::TextSensor *target);
  void add_diagnostic_sensor(const char *field, sensor::Sensor *target);
  void add_diagnostic_binary_sensor(const char *field, binary_sensor::BinarySensor *target);
  void set_active_connections(uint32_t v) { diagnostics_[0].value = v; }
  void set_total_registrations(uint32_t v) { diagnostics_[1].value = v; }
  void set_decoded_frames(uint32_t v) { diagnostics_[2].value = v; }
  void set_crc_failures(uint32_t v) { diagnostics_[3].value = v; }
  void set_dropped_events(uint32_t v) { diagnostics_[4].value = v; }
  void set_free_heap(uint32_t v) { diagnostics_[5].value = v; }
  void set_tls_ready(bool v) { readiness_[0].value = v; }
  void set_dns_ready(bool v) { readiness_[1].value = v; }
  void set_telemetry_timeout(uint32_t seconds) { telemetry_timeout_ms_ = uint64_t(seconds) * 1000; }
#ifdef USE_TIME
  void set_time_source(time::RealTimeClock *clock) { clock_ = clock; }
#endif
#ifdef USE_FOXESS_CLOUD_RELAY
  void set_relay_status(text_sensor::TextSensor *target) { relay_status_ = target; }
#endif
  void update(const InverterRegistry &registry, uint64_t now_ms);

 protected:
  struct PublicationState {
    bool initialized{false};
    std::array<double, 21> numbers{};
    // -1 = unknown, 0 = false, 1 = true.
    std::array<int, 4> binaries{{-1, -1, -1, -1}};
    std::array<std::string, 11> texts{};
    uint64_t fault_ms{0};
    std::string fault_timestamp;
  };
  struct InverterEntities {
    InverterEntityConfig config;
    PublicationState published;
  };
  struct Diagnostic {
    sensor::Sensor *target{nullptr};
    uint32_t value{0}, published{0};
    bool initialized{false};
  };
  struct Readiness {
    binary_sensor::BinarySensor *target{nullptr};
    bool value{false}, published{false}, initialized{false};
  };
  InverterEntityConfig &find_or_create_config(const std::string &serial);
#ifdef USE_FOXESS_CLOUD_RELAY
  text_sensor::TextSensor *relay_status_{nullptr};
  std::string relay_summary_, published_relay_status_;
#endif
  std::vector<InverterEntities> inverters_;
  std::array<Diagnostic, 6> diagnostics_{};
  std::array<Readiness, 2> readiness_{};
  uint64_t telemetry_timeout_ms_{300000};
  uint64_t last_diagnostics_ms_{0};
  bool diagnostics_initialized_{false};
#ifdef USE_TIME
  time::RealTimeClock *clock_{nullptr};
#endif
};

}  // namespace esphome::foxess_gateway
