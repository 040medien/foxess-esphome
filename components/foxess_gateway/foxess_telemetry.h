#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <string>
namespace esphome::foxess_gateway {
struct FoxessTelemetry {
  int32_t ac_power_w{}, export_power_w{};
  double ac_voltage_v{}, ac_current_a{}, ac_frequency_hz{};
  std::array<double, 4> pv_voltage_v{}, pv_current_a{};
  std::array<uint16_t, 4> pv_power_w{};
  uint32_t pv_total_w{};
  uint8_t pv_count{2};
  double temperature_c{}, generation_kwh{}, export_total_kwh{};
  uint16_t operating_state{}, sequence{};
  bool fault_active{};
  // Preserve every raw word, including unknown values, for diagnostics/redecode.
  std::array<uint16_t, 119> raw{};
};
bool decode_telemetry(const uint8_t *payload, size_t length, const std::string &model, FoxessTelemetry &out);
const char *operating_state_name(uint16_t code);
}
