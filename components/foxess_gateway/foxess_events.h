#pragma once
#include "foxess_telemetry.h"
#include <string>
namespace esphome::foxess_gateway {
enum class SessionMode { LOCAL, FALLBACK, RELAY };
enum class EventType { REGISTERED, READY, METADATA, TELEMETRY, FAULT, DISCONNECTED };
struct InverterSnapshot {
  std::string serial, model, firmware, module, family, mesh_role, mesh_peer_serial;
  std::string last_fault_code, last_fault_message;
  uint64_t last_fault_ms{}, last_telemetry_ms{};
  FoxessTelemetry telemetry{};
  bool has_telemetry{false};
};
struct FoxessEvent {
  EventType type{};
  uint32_t session_id{};
  uint64_t timestamp_ms{};
  InverterSnapshot inverter{};
};
}
