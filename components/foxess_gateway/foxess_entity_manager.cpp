#include "foxess_entity_manager.h"

#include <cmath>
#include <cstring>
#include <string_view>
#ifdef USE_TIME
#include <ctime>
#include "esphome/components/time/real_time_clock.h"
#endif
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "foxess_faults.h"

namespace esphome::foxess_gateway {
namespace {
template<typename T> struct Field { const char *name; T InverterEntityConfig::*member; };
const Field<sensor::Sensor *> NUMBERS[] = {
    {"ac_power", &InverterEntityConfig::ac_power},
    {"export_power", &InverterEntityConfig::export_power},
    {"ac_voltage_v", &InverterEntityConfig::ac_voltage_v},
    {"ac_current_a", &InverterEntityConfig::ac_current_a},
    {"ac_frequency_hz", &InverterEntityConfig::ac_frequency_hz},
    {"pv_power", &InverterEntityConfig::pv_power},
    {"pv1_power", &InverterEntityConfig::pv1_power},
    {"pv2_power", &InverterEntityConfig::pv2_power},
    {"pv3_power", &InverterEntityConfig::pv3_power},
    {"pv4_power", &InverterEntityConfig::pv4_power},
    {"pv1_voltage", &InverterEntityConfig::pv1_voltage},
    {"pv2_voltage", &InverterEntityConfig::pv2_voltage},
    {"pv3_voltage", &InverterEntityConfig::pv3_voltage},
    {"pv4_voltage", &InverterEntityConfig::pv4_voltage},
    {"pv1_current", &InverterEntityConfig::pv1_current},
    {"pv2_current", &InverterEntityConfig::pv2_current},
    {"pv3_current", &InverterEntityConfig::pv3_current},
    {"pv4_current", &InverterEntityConfig::pv4_current},
    {"temperature_c", &InverterEntityConfig::temperature_c},
    {"generation_kwh", &InverterEntityConfig::generation_kwh},
    {"export_total_kwh", &InverterEntityConfig::export_total_kwh},
};
const Field<binary_sensor::BinarySensor *> BINARIES[] = {
    {"connected", &InverterEntityConfig::connected},
    {"telemetry_fresh", &InverterEntityConfig::telemetry_fresh},
    {"running", &InverterEntityConfig::running},
    {"fault_active", &InverterEntityConfig::fault_active},
};
const Field<text_sensor::TextSensor *> TEXTS[] = {
    {"model", &InverterEntityConfig::model}, {"firmware", &InverterEntityConfig::firmware},
    {"module", &InverterEntityConfig::module}, {"family", &InverterEntityConfig::family},
    {"operating_state", &InverterEntityConfig::operating_state},
    {"mesh_role", &InverterEntityConfig::mesh_role},
    {"mesh_peer_serial", &InverterEntityConfig::mesh_peer_serial},
    {"last_fault_code", &InverterEntityConfig::last_fault_code},
    {"last_fault_message", &InverterEntityConfig::last_fault_message},
    {"last_fault_timestamp", &InverterEntityConfig::last_fault_timestamp},
    {"relay_mode", &InverterEntityConfig::relay_mode},
};
constexpr const char *DIAGNOSTICS[] = {"active_connections", "total_registrations", "decoded_frames",
                                     "crc_failures", "dropped_events", "free_heap"};
constexpr const char *READINESS[] = {"tls_ready", "dns_ready"};
const char *mode_name(const SessionMode *mode) {
  if (!mode) return "No established session";
  switch (*mode) {
    case SessionMode::LOCAL: return "Local";
    case SessionMode::FALLBACK: return "Local fallback";
    case SessionMode::RELAY: return "Relaying";
  }
  return "No established session";
}
bool same_number(double a, double b) {
  return (std::isnan(a) && std::isnan(b)) || a == b;
}
}

InverterEntityConfig &FoxessEntityManager::find_or_create_config(const std::string &serial) {
  for (auto &entry : inverters_) if (entry.config.serial == serial) return entry.config;
  inverters_.emplace_back();
  inverters_.back().config.serial = serial;
  return inverters_.back().config;
}
void FoxessEntityManager::set_sensor_field(const std::string &serial, const char *field, sensor::Sensor *target) {
  if (!field || !target) return;
  for (const auto &f : NUMBERS) if (std::strcmp(field, f.name) == 0) {
    find_or_create_config(serial).*f.member = target;
    return;
  }
}
void FoxessEntityManager::set_binary_sensor_field(const std::string &serial, const char *field, binary_sensor::BinarySensor *target) {
  if (!field || !target) return;
  for (const auto &f : BINARIES) if (std::strcmp(field, f.name) == 0) {
    find_or_create_config(serial).*f.member = target;
    return;
  }
}
void FoxessEntityManager::set_text_sensor_field(const std::string &serial, const char *field, text_sensor::TextSensor *target) {
  if (!field || !target) return;
  for (const auto &f : TEXTS) if (std::strcmp(field, f.name) == 0) {
    find_or_create_config(serial).*f.member = target;
    return;
  }
}
void FoxessEntityManager::add_diagnostic_sensor(const char *field, sensor::Sensor *target) {
  if (!field || !target) return;
  for (size_t i = 0; i < diagnostics_.size(); ++i)
    if (std::strcmp(field, DIAGNOSTICS[i]) == 0) { diagnostics_[i].target = target; return; }
}
void FoxessEntityManager::add_diagnostic_binary_sensor(const char *field, binary_sensor::BinarySensor *target) {
  if (!field || !target) return;
  for (size_t i = 0; i < readiness_.size(); ++i)
    if (std::strcmp(field, READINESS[i]) == 0) { readiness_[i].target = target; return; }
}

void FoxessEntityManager::update(const InverterRegistry &registry, uint64_t now_ms) {
  // Diagnostics are independent of inverter presence and changes. Sample numeric
  // counters at most every ten seconds; readiness transitions are immediate.
  for (auto &d : readiness_) if (d.target && (!d.initialized || d.value != d.published)) {
    d.target->publish_state(d.value);
    d.published = d.value;
    d.initialized = true;
  }
  if (!diagnostics_initialized_ || now_ms - last_diagnostics_ms_ >= DIAGNOSTIC_INTERVAL_MS) {
    diagnostics_initialized_ = true;
    last_diagnostics_ms_ = now_ms;
    for (auto &d : diagnostics_) if (d.target && (!d.initialized || d.value != d.published)) {
      d.target->publish_state(d.value);
      d.published = d.value;
      d.initialized = true;
    }
  }

#ifdef USE_FOXESS_CLOUD_RELAY
  if (relay_status_) {
    auto &summary = relay_summary_;
    summary.clear();
    for (const auto &device : registry.devices()) {
      const auto *mode = device.second.session_mode();
      if (!mode) continue;
      if (!summary.empty()) summary += ", ";
      summary.append(device.first).append(" ").append(mode_name(mode));
    }
    if (summary.empty()) summary = mode_name(nullptr);
    if (summary != published_relay_status_) {
      published_relay_status_ = summary;
      relay_status_->publish_state(published_relay_status_);
    }
  }
#endif

  for (auto &entry : inverters_) {
    auto &cfg = entry.config;
    auto &pub = entry.published;
    auto it = registry.devices().find(cfg.serial);
    const InverterSnapshot *snapshot = nullptr;
    bool connected = false;
    if (it != registry.devices().end()) {
      snapshot = &it->second.latest;
      connected = !it->second.live_sessions.empty();
    }
    const bool fresh = connected && snapshot && snapshot->has_telemetry &&
        now_ms >= snapshot->last_telemetry_ms && now_ms - snapshot->last_telemetry_ms < telemetry_timeout_ms_;
    std::array<double, 21> values;
    values.fill(NAN);
    if (fresh) {
      const auto &t = snapshot->telemetry;
      values[0] = t.ac_power_w; values[1] = t.export_power_w;
      values[2] = t.ac_voltage_v; values[3] = t.ac_current_a; values[4] = t.ac_frequency_hz;
      values[5] = t.pv_total_w;
      for (size_t i = 0; i < 4 && i < t.pv_count; ++i) {
        values[6+i] = t.pv_power_w[i]; values[10+i] = t.pv_voltage_v[i]; values[14+i] = t.pv_current_a[i];
      }
      values[18] = t.temperature_c; values[19] = t.generation_kwh; values[20] = t.export_total_kwh;
    }
    for (size_t i = 0; i < values.size(); ++i) {
      auto *target = cfg.*NUMBERS[i].member;
      if (target && (!pub.initialized || !same_number(values[i], pub.numbers[i])))
        target->publish_state(static_cast<float>(values[i]));
    }
    pub.numbers = values;
    const bool supports_faults = snapshot && supports_ac_fault_history(snapshot->model);
    std::array<int, 4> binaries{{connected ? 1 : 0, fresh ? 1 : 0,
        fresh ? int(snapshot->telemetry.operating_state == 4) : -1,
        fresh && supports_faults ? int(snapshot->telemetry.fault_active) : -1}};
    for (size_t i = 0; i < binaries.size(); ++i) {
      auto *target = cfg.*BINARIES[i].member;
      if (target && (!pub.initialized || binaries[i] != pub.binaries[i])) {
        if (binaries[i] < 0) target->invalidate_state();
        else target->publish_state(binaries[i] != 0);
      }
    }
    pub.binaries = binaries;

    // Metadata and last-fault history persist across loss of telemetry. Empty
    // values are meaningful (e.g. follower -> root clears mesh_peer_serial).
    std::array<std::string_view, 11> texts{};
    texts[10] = mode_name(it == registry.devices().end() ? nullptr : it->second.session_mode());
    texts[3] = "unknown";
    texts[4] = fresh ? operating_state_name(snapshot->telemetry.operating_state) : "unknown";
    if (snapshot) {
      texts[0] = snapshot->model; texts[1] = snapshot->firmware; texts[2] = snapshot->module;
      if (!snapshot->family.empty()) texts[3] = snapshot->family;
      texts[5] = snapshot->mesh_role; texts[6] = snapshot->mesh_peer_serial;
      if (supports_faults) {
        texts[7] = snapshot->last_fault_code; texts[8] = snapshot->last_fault_message;
        if (pub.fault_ms != snapshot->last_fault_ms) {
          pub.fault_ms = snapshot->last_fault_ms;
          pub.fault_timestamp.clear();
        }
#ifdef USE_TIME
        // Never label boot-relative milliseconds as an epoch timestamp. Wait
        // for a valid wall clock, then resolve each fault once (no time drift).
        if (cfg.last_fault_timestamp && clock_ && pub.fault_ms && pub.fault_timestamp.empty() && now_ms >= pub.fault_ms) {
          const auto wall_now = clock_->now();
          const uint64_t age_s = (now_ms - pub.fault_ms) / 1000;
          if (wall_now.is_valid() && uint64_t(wall_now.timestamp) >= age_s) {
            const std::time_t epoch = wall_now.timestamp - age_s;
            std::tm utc{};
            char buffer[24];
            if (gmtime_r(&epoch, &utc) && std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc))
              pub.fault_timestamp = buffer;
          }
        }
#endif
        texts[9] = pub.fault_timestamp;
      }
    }
    for (size_t i = 0; i < texts.size(); ++i) {
      auto *target = cfg.*TEXTS[i].member;
      if (target && (!pub.initialized || texts[i] != pub.texts[i])) {
        pub.texts[i].assign(texts[i].data() ? texts[i].data() : "", texts[i].size());
        target->publish_state(pub.texts[i]);
      }
    }
    pub.initialized = true;
  }
}
}  // namespace esphome::foxess_gateway
