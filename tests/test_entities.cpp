// Compile and exercise the production manager; only ESPHome entity/clock IO
// is mocked. There is deliberately no copied publication algorithm here.
#include "foxess_entity_manager.h"
#include "fixtures/golden.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace esphome;
using namespace esphome::foxess_gateway;

struct Pipeline {
  LiveSessionTable sessions;
  InverterRegistry registry;
  FoxessEntityManager manager;
  void connect(uint32_t id, const std::string &serial) {
    sessions.register_session(id, serial);
    registry.reconcile_sessions(sessions.snapshot());
  }
  void disconnect(uint32_t id) {
    sessions.unregister_session(id);
    registry.reconcile_sessions(sessions.snapshot());
  }
  void frame(uint32_t id, const std::string &serial, uint64_t at, int power = 800, const std::string &model = "M1-800-E") {
    FoxessEvent e;
    e.type = EventType::TELEMETRY;
    e.session_id = id; e.timestamp_ms = at;
    e.inverter.serial = serial; e.inverter.model = model;
    e.inverter.has_telemetry = true; e.inverter.last_telemetry_ms = at;
    auto &t = e.inverter.telemetry;
    t.ac_power_w = power; t.export_power_w = -40;
    t.ac_voltage_v = 230.125; t.ac_current_a = 3.5; t.ac_frequency_hz = 50;
    t.pv_total_w = 900; t.pv_count = model[0] == 'Q' ? 4 : 2;
    for (size_t i = 0; i < 4; ++i) {
      t.pv_power_w[i] = 100 + i; t.pv_voltage_v[i] = 35 + i; t.pv_current_a[i] = 2 + i;
    }
    t.generation_kwh = 1234.125; t.export_total_kwh = 1200.25;
    t.temperature_c = -12.5; t.operating_state = 4;
    assert(registry.apply(e));
  }
  void update(uint64_t at) { manager.update(registry, at); }
};

int main() {
  {
    Pipeline p;
    text_sensor::TextSensor mode;
    p.manager.set_text_sensor_field("A", "relay_mode", &mode);
    p.update(0);
    assert(mode.state == "No established session");
    p.sessions.register_session(1, "A", SessionMode::FALLBACK);
    p.registry.reconcile_sessions(p.sessions.snapshot());
    p.update(1);
    assert(mode.state == "Local fallback");
    p.frame(1, "A", 2);
    p.sessions.register_session(2, "A", SessionMode::RELAY);
    p.registry.reconcile_sessions(p.sessions.snapshot());
    p.update(3);  // No registration notification delivered.
    assert(mode.state == "Local fallback");
    p.frame(2, "A", 4);
    p.update(4);
    assert(mode.state == "Relaying");
    p.disconnect(2);
    p.update(5);
    assert(mode.state == "Local fallback");
    const auto generation = p.sessions.generation();
    p.sessions.set_mode(1, SessionMode::LOCAL);
    assert(p.sessions.generation() == generation + 1);
    p.registry.reconcile_sessions(p.sessions.snapshot());
    p.update(6);
    assert(mode.state == "Local");
    p.disconnect(1);
    p.update(7);
    assert(mode.state == "No established session");
  }

  // Python-generated golden vectors pass through the REAL decoder, registry,
  // and manager, checking every exposed numeric field after ESPHome float conversion.
  for (const auto &c : golden::cases) {
    Pipeline p;
    sensor::Sensor targets[21];
    const char *fields[] = {"ac_power", "export_power", "ac_voltage_v", "ac_current_a", "ac_frequency_hz", "pv_power",
      "pv1_power", "pv2_power", "pv3_power", "pv4_power", "pv1_voltage", "pv2_voltage", "pv3_voltage", "pv4_voltage",
      "pv1_current", "pv2_current", "pv3_current", "pv4_current", "temperature_c", "generation_kwh", "export_total_kwh"};
    const size_t expected_index[] = {0, 1, 2, 3, 4, 5, 15, 18, 21, 24, 13, 16, 19, 22, 14, 17, 20, 23, 6, 7, 8};
    for (size_t i = 0; i < 21; ++i) p.manager.set_sensor_field("A", fields[i], &targets[i]);
    p.connect(1, "A");
    FoxessEvent e; e.type = EventType::TELEMETRY; e.session_id = 1; e.timestamp_ms = 100;
    e.inverter.serial = "A"; e.inverter.model = c.model;
    e.inverter.has_telemetry = true; e.inverter.last_telemetry_ms = 100;
    assert(decode_telemetry(c.payload, 238, c.model, e.inverter.telemetry));
    assert(p.registry.apply(e)); p.update(100); p.update(101);
    for (size_t i = 0; i < 21; ++i) {
      const bool missing = c.expected[12] == 2 && (i == 8 || i == 9 || i == 12 || i == 13 || i == 16 || i == 17);
      if (missing) assert(std::isnan(targets[i].state));
      else assert(targets[i].state == static_cast<float>(c.expected[expected_index[i]]));
      assert(targets[i].publish_count == 1);
    }
  }
  // Unknown before registration AND before first telemetry, published once.
  {
    Pipeline p;
    sensor::Sensor power, energy;
    binary_sensor::BinarySensor connected, fresh, running, fault;
    p.manager.set_sensor_field("A", "ac_power", &power);
    p.manager.set_sensor_field("A", "generation_kwh", &energy);
    p.manager.set_binary_sensor_field("A", "connected", &connected);
    p.manager.set_binary_sensor_field("A", "telemetry_fresh", &fresh);
    p.manager.set_binary_sensor_field("A", "running", &running);
    p.manager.set_binary_sensor_field("A", "fault_active", &fault);
    p.update(0); p.update(1);
    assert(std::isnan(power.state) && std::isnan(energy.state));
    assert(power.publish_count == 1 && !connected.state && !fresh.state);
    assert(!running.has_state() && !fault.has_state());
    p.connect(1, "A"); p.update(20);
    assert(connected.state && !fresh.state && power.publish_count == 1);
    p.frame(1, "A", 100); p.update(100);
    assert(power.state == 800 && energy.state == 1234.125f && running.state && !fault.state);
    p.update(101);
    assert(power.publish_count == 2 && energy.publish_count == 2 && running.publish_count == 1);
    // Per-field suppression: a power change must not republish lifetime energy.
    p.frame(1, "A", 200, 801); p.update(200);
    assert(power.state == 801 && energy.publish_count == 2);
    p.disconnect(1); p.update(201); p.update(202);
    assert(!connected.state && !fresh.state && !running.has_state() && !fault.has_state());
    assert(std::isnan(power.state) && power.publish_count == 4);
  }
  // Configured timeout boundary, staleness, then recovery of identical readings.
  {
    Pipeline p; sensor::Sensor power; binary_sensor::BinarySensor fresh;
    p.manager.set_telemetry_timeout(2);
    p.manager.set_sensor_field("A", "ac_power", &power);
    p.manager.set_binary_sensor_field("A", "telemetry_fresh", &fresh);
    p.connect(1, "A"); p.frame(1, "A", 100);
    p.update(2099); assert(fresh.state && power.state == 800);
    p.update(2100); assert(!fresh.state && std::isnan(power.state));
    p.update(2101); assert(power.publish_count == 2);
    p.frame(1, "A", 2200); p.update(2200);
    assert(fresh.state && power.state == 800 && power.publish_count == 3);
  }
  // Unsupported PV strings remain unknown without NaN publication storms.
  // Q1 fault interpretation remains unknown, not a reassuring false.
  {
    Pipeline p; sensor::Sensor pv3; binary_sensor::BinarySensor fault;
    p.manager.set_sensor_field("A", "pv3_power", &pv3);
    p.manager.set_binary_sensor_field("A", "fault_active", &fault);
    p.connect(1, "A"); p.frame(1, "A", 100); p.update(100); p.update(101);
    assert(std::isnan(pv3.state) && pv3.publish_count == 1 && fault.has_state());
    p.frame(1, "A", 200, 800, "Q1-2000-E"); p.update(200);
    assert(pv3.state == 102 && !fault.has_state());
  }
  // A unchanged must not starve B or gateway diagnostics.
  {
    Pipeline p; sensor::Sensor a, b, frames;
    p.manager.set_sensor_field("A", "ac_power", &a);
    p.manager.set_sensor_field("B", "ac_power", &b);
    p.manager.add_diagnostic_sensor("decoded_frames", &frames);
    p.connect(1, "A"); p.connect(2, "B");
    p.frame(1, "A", 100); p.frame(2, "B", 100, 1000); p.update(100);
    p.frame(2, "B", 200, 1100); p.update(200);
    assert(a.publish_count == 1 && b.state == 1100);
    p.manager.set_decoded_frames(42); p.update(10100);
    assert(frames.state == 42);
  }
  // Latest owner, reconnect retention, and older live owner reclamation.
  {
    Pipeline p; sensor::Sensor power;
    p.manager.set_sensor_field("A", "ac_power", &power);
    p.connect(1, "A"); p.frame(1, "A", 100); p.update(100);
    p.connect(2, "A"); p.update(101);
    assert(power.state == 800 && power.publish_count == 1);
    p.frame(2, "A", 200, 900); p.update(200); assert(power.state == 900);
    p.disconnect(2); p.frame(1, "A", 300, 700); p.update(300);
    assert(power.state == 700);
  }
  // Mesh parent clears on follower -> root; model and history persist offline.
  {
    Pipeline p; text_sensor::TextSensor peer, role, model, code, message, op;
    binary_sensor::BinarySensor fault;
    p.manager.set_binary_sensor_field("A", "fault_active", &fault);
    p.manager.set_text_sensor_field("A", "mesh_peer_serial", &peer);
    p.manager.set_text_sensor_field("A", "mesh_role", &role);
    p.manager.set_text_sensor_field("A", "model", &model);
    p.manager.set_text_sensor_field("A", "last_fault_code", &code);
    p.manager.set_text_sensor_field("A", "last_fault_message", &message);
    p.manager.set_text_sensor_field("A", "operating_state", &op);
    p.connect(1, "A"); p.frame(1, "A", 100);
    FoxessEvent e; e.type = EventType::METADATA; e.session_id = 1; e.timestamp_ms = 110;
    e.inverter = p.registry.devices().at("A").latest;
    e.inverter.mesh_role = "follower"; e.inverter.mesh_peer_serial = "ROOT";
    e.inverter.last_fault_code = "4158"; e.inverter.last_fault_message = "AC Under Voltage";
    e.inverter.last_fault_ms = 100;
    e.inverter.telemetry.fault_active = true;
    assert(p.registry.apply(e)); p.update(110);
    assert(peer.state == "ROOT" && code.state == "4158" && op.state == "running" && fault.state);
    e.timestamp_ms = 120; e.inverter.mesh_role = "root"; e.inverter.mesh_peer_serial.clear();
    assert(p.registry.apply(e)); p.update(120);
    assert(peer.state.empty() && role.state == "root");
    // A new owner without metadata must not erase the root role or history.
    p.connect(2, "A"); p.frame(2, "A", 125); p.update(125);
    assert(role.state == "root" && peer.state.empty() && code.state == "4158" && !fault.state);
    p.disconnect(1); p.disconnect(2); p.update(130);
    assert(!fault.has_state());
    assert(model.state == "M1-800-E" && code.state == "4158" && !message.state.empty() && op.state == "unknown");
  }
  // All diagnostics work with NO registered/configured inverter, bounded cadence,
  // initial zeros, changed-only publications, and immediate readiness transitions.
  {
    Pipeline p; sensor::Sensor sensors[6]; binary_sensor::BinarySensor tls, dns;
    const char *fields[] = {"active_connections", "total_registrations", "decoded_frames", "crc_failures", "dropped_events", "free_heap"};
    for (size_t i = 0; i < 6; ++i) p.manager.add_diagnostic_sensor(fields[i], &sensors[i]);
    p.manager.add_diagnostic_binary_sensor("tls_ready", &tls);
    p.manager.add_diagnostic_binary_sensor("dns_ready", &dns);
    p.update(0);
    for (auto &s : sensors) assert(s.state == 0 && s.publish_count == 1);
    p.manager.set_active_connections(2); p.manager.set_total_registrations(5);
    p.manager.set_decoded_frames(100); p.manager.set_crc_failures(3);
    p.manager.set_dropped_events(4); p.manager.set_free_heap(200000);
    p.manager.set_tls_ready(true); p.manager.set_dns_ready(true); p.update(1);
    assert(tls.state && dns.state && sensors[0].state == 0);
    p.update(10000);
    const float expected[] = {2, 5, 100, 3, 4, 200000};
    for (size_t i = 0; i < 6; ++i) assert(sensors[i].state == expected[i] && sensors[i].publish_count == 2);
    p.update(20000);
    for (auto &s : sensors) assert(s.publish_count == 2);
    p.manager.set_dns_ready(false); p.update(20001);
    assert(!dns.state && dns.publish_count == 3 && tls.publish_count == 2);
  }
#ifdef USE_TIME
  // Uptime is never exposed as UTC; delayed time sync resolves a fault once.
  {
    Pipeline p; text_sensor::TextSensor timestamp; time::RealTimeClock clock;
    p.manager.set_time_source(&clock);
    p.manager.set_text_sensor_field("A", "last_fault_timestamp", &timestamp);
    p.connect(1, "A"); p.frame(1, "A", 1000);
    FoxessEvent e; e.type = EventType::FAULT; e.session_id = 1; e.timestamp_ms = 1000;
    e.inverter = p.registry.devices().at("A").latest;
    e.inverter.last_fault_ms = 1000; e.inverter.last_fault_code = "4158";
    assert(p.registry.apply(e)); p.update(1000); assert(timestamp.state.empty());
    clock.current.timestamp = 1700000005; p.update(6000);
    assert(timestamp.state == "2023-11-14T22:13:20Z");
    clock.current.timestamp += 100; p.update(7000);
    assert(timestamp.state == "2023-11-14T22:13:20Z" && timestamp.publish_count == 2);
  }
#endif
  std::puts("Production entity manager tests passed.");
}
