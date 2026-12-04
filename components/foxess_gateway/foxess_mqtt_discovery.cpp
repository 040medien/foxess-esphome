#include "foxess_mqtt_discovery.h"

#ifdef USE_FOXESS_MQTT_DISCOVERY
#include <cstdio>
#include <ctime>
#include <string_view>
#include "esphome/components/json/json_util.h"
#include "esphome/components/mqtt/mqtt_client.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif
#include "foxess_faults.h"

namespace esphome::foxess_gateway {
namespace {
constexpr char GATEWAY_ID[] = "foxess_local_gateway";
constexpr const char *DEBUG_FIELDS[] = {
    "sequence", "operating_state_code", "raw_u16_000", "raw_u16_002", "raw_u16_096",
    "raw_u16_098", "raw_u16_100", "raw_u16_102", "raw_u16_104", "raw_u16_106", "raw_u16_154", "raw_u16_156",
};

struct Measurement {
  const char *key;
  const char *name;
  const char *unit;
  const char *device_class;
  const char *scalar_topic;
};

constexpr Measurement MEASUREMENTS[] = {
    {"r_power_w", "AC Power", "W", "power", "0/ac/power"},
    {"export_power_w", "Export Power", "W", "power", "0/ac/export_power"},
    {"r_voltage_v", "AC Voltage", "V", "voltage", "0/ac/voltage"},
    {"r_current_a", "AC Current", "A", "current", "0/ac/current"},
    {"r_frequency_hz", "AC Frequency", "Hz", "frequency", "0/ac/frequency"},
    {"pv_power_w", "PV Power", "W", "power", "0/power"},
    {"pv1_power_w", "PV1 Power", "W", "power", "1/power"},
    {"pv1_voltage_v", "PV1 Voltage", "V", "voltage", "1/voltage"},
    {"pv1_current_a", "PV1 Current", "A", "current", "1/current"},
    {"pv2_power_w", "PV2 Power", "W", "power", "2/power"},
    {"pv2_voltage_v", "PV2 Voltage", "V", "voltage", "2/voltage"},
    {"pv2_current_a", "PV2 Current", "A", "current", "2/current"},
    {"inverter_temperature_c", "Inverter Temperature", "°C", "temperature", "0/temperature"},
    {"generation_kwh", "Total Generation", "kWh", "energy", "0/yieldtotal"},
    {"export_total_kwh", "Total Grid Export", "kWh", "energy", nullptr},
    {"pv3_power_w", "PV3 Power", "W", "power", "3/power"},
    {"pv3_voltage_v", "PV3 Voltage", "V", "voltage", "3/voltage"},
    {"pv3_current_a", "PV3 Current", "A", "current", "3/current"},
    {"pv4_power_w", "PV4 Power", "W", "power", "4/power"},
    {"pv4_voltage_v", "PV4 Voltage", "V", "voltage", "4/voltage"},
    {"pv4_current_a", "PV4 Current", "A", "current", "4/current"},
};
constexpr size_t TWO_CHANNEL_FIELDS = 15;
constexpr size_t FOUR_CHANNEL_FIELDS = sizeof(MEASUREMENTS) / sizeof(MEASUREMENTS[0]);

bool publish_json(const std::string &topic, const json::json_build_t &build, bool retain = true) {
  const auto payload = json::build_json(build);
  return payload.size() > 2 && mqtt::global_mqtt_client->publish(topic, payload.c_str(), payload.size(), 0, retain);
}

void add_availability(JsonArray availability, const std::string &topic) {
  JsonObject entry = availability.add<JsonObject>();
  entry["topic"] = topic;
  entry["payload_available"] = "online";
  entry["payload_not_available"] = "offline";
}

void add_if_set(JsonObject object, const char *key, const std::string &value) {
  if (!value.empty()) object[key] = value;
}

std::string scalar_number(double value, bool integer) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), integer ? "%.0f" : "%.3f", value);
  std::string result(buffer);
  if (!integer) {
    const size_t decimal = result.find('.');
    while (result.size() > decimal + 2 && result.back() == '0') result.pop_back();
  }
  return result;
}

bool valid_serial(const std::string &serial) {
  return !serial.empty() && serial.find_first_not_of(
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
}
}

void FoxessMqttDiscovery::configure(const std::string &topic_prefix, const std::string &discovery_prefix,
                                   bool retain, uint32_t expire_after) {
  topic_prefix_ = topic_prefix;
  discovery_prefix_ = discovery_prefix;
  retain_ = retain;
  expire_after_ = expire_after;
}

bool FoxessMqttDiscovery::publish_gateway() const {
  return publish_json(discovery_prefix_ + "/binary_sensor/" + GATEWAY_ID + "/connected/config",
                      [&](JsonObject config) {
    config["name"] = "Connected";
    config["unique_id"] = "foxess_local_gateway_connected";
    config["object_id"] = "foxess_local_gateway_connected";
    config["state_topic"] = topic_prefix_ + "/status";
    config["payload_on"] = "online";
    config["payload_off"] = "offline";
    config["device_class"] = "connectivity";
    config["entity_category"] = "diagnostic";
    JsonObject device = config["device"].to<JsonObject>();
    device["identifiers"].to<JsonArray>().add(GATEWAY_ID);
    device["name"] = "FoxESS Local Gateway";
    device["manufacturer"] = "FoxESS Local Gateway";
    device["model"] = "Local MQTT gateway";
  });
}

bool FoxessMqttDiscovery::publish_discovery(const InverterSnapshot &inverter, uint8_t pv_count) const {
  const std::string id = "foxess_" + inverter.serial;
  const std::string base = topic_prefix_ + "/" + inverter.serial;
  const std::string status_topic = topic_prefix_ + "/status";
  const std::string availability_topic = base + "/availability";
  const std::string state_topic = base + "/state";
  const auto custom_name = names_.find(inverter.serial);

  auto publish = [&](const char *domain, const char *key, const char *name, const auto &configure) {
    return publish_json(discovery_prefix_ + "/" + domain + "/" + id + "/" + key + "/config",
                        [&](JsonObject config) {
      config["name"] = name;
      const std::string unique_id = id + "_" + key;
      config["unique_id"] = unique_id;
      config["object_id"] = unique_id;
      JsonObject device = config["device"].to<JsonObject>();
      device["identifiers"].to<JsonArray>().add(id);
      device["name"] = custom_name == names_.end() ? inverter.serial : custom_name->second;
      device["manufacturer"] = "FoxESS";
      device["model"] = inverter.model.empty() ? "FoxESS inverter" : inverter.model;
      device["serial_number"] = inverter.serial;
      add_if_set(device, "sw_version", inverter.firmware);
      add_if_set(device, "hw_version", inverter.module);
      device["via_device"] = GATEWAY_ID;

      JsonArray availability = config["availability"].to<JsonArray>();
      add_availability(availability, status_topic);
      if (std::string_view(key) == "telemetry_connected") {
        config["state_topic"] = availability_topic;
      } else {
        config["state_topic"] = state_topic;
        add_availability(availability, availability_topic);
        config["availability_mode"] = "all";
      }
      configure(config);
    });
  };

  bool ok = publish("binary_sensor", "telemetry_connected", "Telemetry Connected", [](JsonObject config) {
    config["payload_on"] = "online";
    config["payload_off"] = "offline";
    config["device_class"] = "connectivity";
    config["entity_category"] = "diagnostic";
  });

  auto sensor = [&](const char *key, const char *name, const char *unit, const char *device_class) {
    ok = publish("sensor", key, name, [&](JsonObject config) {
      config["value_template"] = std::string("{{ value_json.") + key + " }}";
      if (expire_after_) config["expire_after"] = expire_after_;
      config["device_class"] = device_class;
      if (unit) {
        config["unit_of_measurement"] = unit;
        config["state_class"] = std::string_view(device_class) == "energy" ? "total_increasing" : "measurement";
      } else {
        JsonArray options = config["options"].to<JsonArray>();
        options.add("standby");
        options.add("running");
        options.add("unknown");
      }
    }) && ok;
  };
  for (size_t i = 0; i < (pv_count == 4 ? FOUR_CHANNEL_FIELDS : TWO_CHANNEL_FIELDS); ++i) {
    const auto &field = MEASUREMENTS[i];
    sensor(field.key, field.name, field.unit, field.device_class);
  }
  sensor("operating_state", "Operating State", nullptr, "enum");

  auto binary = [&](const char *key, const char *name, const char *device_class, const char *value, bool diagnostic) {
    ok = publish("binary_sensor", key, name, [&](JsonObject config) {
      config["value_template"] = value;
      config["payload_on"] = "ON";
      config["payload_off"] = "OFF";
      config["device_class"] = device_class;
      if (diagnostic) config["entity_category"] = "diagnostic";
      if (expire_after_) config["expire_after"] = expire_after_;
    }) && ok;
  };
  binary("running", "Running", "running", "{{ 'ON' if value_json.operating_state == 'running' else 'OFF' }}", false);

  auto diagnostic = [&](const char *key, const char *name, const char *value, const char *device_class = nullptr) {
    ok = publish("sensor", key, name, [&](JsonObject config) {
      config["entity_category"] = "diagnostic";
      config["value_template"] = value;
      if (device_class) config["device_class"] = device_class;
    }) && ok;
  };

  auto clear = [&](const char *domain, const char *key) {
    ok = mqtt::global_mqtt_client->publish(discovery_prefix_ + "/" + domain + "/" + id + "/" + key + "/config",
                                          "", 0, 0, true) && ok;
  };
  if (supports_ac_fault_history(inverter.model)) {
    binary("fault", "Fault", "problem", "{{ 'ON' if value_json.fault_active else 'OFF' }}", true);
    diagnostic("last_fault_code", "Last Fault Code", "{{ value_json.last_fault_code }}");
    diagnostic("last_fault_message", "Last Fault Message", "{{ value_json.last_fault_message }}");
    diagnostic("last_fault_timestamp", "Last Fault Time",
               "{{ value_json.last_fault_timestamp if value_json.last_fault_timestamp else 'None' }}", "timestamp");
  } else if (!inverter.model.empty()) {
    clear("binary_sensor", "fault");
    clear("sensor", "last_fault_code");
    clear("sensor", "last_fault_message");
    clear("sensor", "last_fault_timestamp");
  }
  diagnostic("mesh_role", "Mesh Role", "{{ value_json.mesh_role | default('') }}");
  diagnostic("mesh_peer_serial", "Mesh Peer Serial", "{{ value_json.mesh_peer_serial | default('') }}");
  clear("sensor", "feedin_power_w");
  for (const auto *key : DEBUG_FIELDS) clear("sensor", key);
  return ok;
}

bool FoxessMqttDiscovery::publish_state(const InverterSnapshot &inverter, const std::string &fault_timestamp) const {
  const std::string base = topic_prefix_ + "/" + inverter.serial;
  const auto &t = inverter.telemetry;
  const double values[] = {
      double(t.ac_power_w), double(t.export_power_w), t.ac_voltage_v, t.ac_current_a, t.ac_frequency_hz,
      double(t.pv_total_w), double(t.pv_power_w[0]), t.pv_voltage_v[0], t.pv_current_a[0],
      double(t.pv_power_w[1]), t.pv_voltage_v[1], t.pv_current_a[1], t.temperature_c,
      t.generation_kwh, t.export_total_kwh, double(t.pv_power_w[2]), t.pv_voltage_v[2], t.pv_current_a[2],
      double(t.pv_power_w[3]), t.pv_voltage_v[3], t.pv_current_a[3],
  };
  static_assert(sizeof(values) / sizeof(values[0]) == FOUR_CHANNEL_FIELDS);
  const size_t count = t.pv_count == 4 ? FOUR_CHANNEL_FIELDS : TWO_CHANNEL_FIELDS;
  const char *operating_state = operating_state_name(t.operating_state);

  bool ok = publish_json(base + "/state", [&](JsonObject state) {
    state["serial"] = inverter.serial;
    add_if_set(state, "model", inverter.model);
    add_if_set(state, "firmware", inverter.firmware);
    add_if_set(state, "module", inverter.module);
    add_if_set(state, "mesh_role", inverter.mesh_role);
    add_if_set(state, "mesh_peer_serial", inverter.mesh_peer_serial);
    add_if_set(state, "last_fault_code", inverter.last_fault_code);
    add_if_set(state, "last_fault_message", inverter.last_fault_message);
    add_if_set(state, "last_fault_timestamp", fault_timestamp);
    for (size_t i = 0; i < count; ++i) {
      const auto &field = MEASUREMENTS[i];
      // ArduinoJson limits significant digits on large doubles. Preserve
      // the decoder's millesimal precision while emitting a JSON number.
      state[field.key] = serialized(scalar_number(values[i], std::string_view(field.unit) == "W"));
    }
    state["operating_state"] = operating_state;
    state["fault_active"] = t.fault_active;
  }, retain_);

  auto *mqtt = mqtt::global_mqtt_client;
  ok = mqtt->publish(base + "/0/status", operating_state, std::char_traits<char>::length(operating_state), 0, retain_) && ok;
  for (size_t i = 0; i < count; ++i) {
    const auto &field = MEASUREMENTS[i];
    if (field.scalar_topic) {
      const auto payload = scalar_number(values[i], std::string_view(field.unit) == "W");
      ok = mqtt->publish(base + "/" + field.scalar_topic, payload, 0, retain_) && ok;
    }
  }
  ok = mqtt->publish(base + "/0/sequence", "", 0, 0, true) && ok;
  ok = mqtt->publish(base + "/0/status_code", "", 0, 0, true) && ok;
  return ok;
}

void FoxessMqttDiscovery::update(const InverterRegistry &registry, uint64_t now_ms) {
  auto *mqtt = mqtt::global_mqtt_client;
  if (topic_prefix_.empty() || !mqtt || !mqtt->is_connected()) {
    gateway_announced_ = false;
    for (auto &[serial, sent] : published_) {
      sent.announced = sent.availability_sent = sent.state_sent = false;
    }
    return;
  }
  if (now_ms < next_update_ms_) return;
  next_update_ms_ = now_ms + 1000;
  if (!gateway_announced_) gateway_announced_ = publish_gateway();

  const auto &devices = registry.devices();
  for (auto it = published_.begin(); it != published_.end();) {
    if (devices.count(it->first)) {
      ++it;
    } else {
      const std::string topic = topic_prefix_ + "/" + it->first + "/availability";
      if (!mqtt->publish(topic, "offline", 7, 0, true)) return;
      it = published_.erase(it);
    }
  }
  for (const auto &[serial, state] : devices) {
    const auto &inverter = state.latest;
    if (!valid_serial(serial) || inverter.serial != serial) continue;
    auto &sent = published_[serial];
    const bool fresh = !state.stale && !state.live_sessions.empty();
    const uint8_t pv_count = inverter.has_telemetry ? inverter.telemetry.pv_count : 2;
    if (!sent.announced || sent.model != inverter.model || sent.firmware != inverter.firmware ||
        sent.module != inverter.module || sent.pv_count != pv_count) {
      if (!publish_discovery(inverter, pv_count)) continue;
      sent.announced = true;
      sent.model = inverter.model;
      sent.firmware = inverter.firmware;
      sent.module = inverter.module;
      sent.pv_count = pv_count;
    }

    if (sent.fault_ms != inverter.last_fault_ms) {
      sent.fault_ms = inverter.last_fault_ms;
      sent.fault_timestamp.clear();
    }
#ifdef USE_TIME
    if (clock_ && sent.fault_ms && sent.fault_timestamp.empty() && now_ms >= sent.fault_ms) {
      const auto wall_now = clock_->utcnow();
      const uint64_t age_s = (now_ms - sent.fault_ms) / 1000;
      if (wall_now.is_valid() && uint64_t(wall_now.timestamp) >= age_s) {
        const std::time_t epoch = wall_now.timestamp - age_s;
        std::tm utc{};
        char buffer[24];
        if (gmtime_r(&epoch, &utc) && std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc)) {
          sent.fault_timestamp = buffer;
          sent.state_sent = false;
        }
      }
    }
#endif

    if (fresh && (!sent.state_sent || sent.event_ms != state.last_event_ms)) {
      sent.state_sent = publish_state(inverter, sent.fault_timestamp);
      sent.event_ms = state.last_event_ms;
    }
    if ((!fresh || sent.state_sent) && (!sent.availability_sent || sent.available != fresh)) {
      sent.availability_sent = mqtt->publish(topic_prefix_ + "/" + serial + "/availability",
                                            fresh ? "online" : "offline", fresh ? 6 : 7, 0, true);
      sent.available = fresh;
    }
  }
}

}
#endif
