#include "foxess_telemetry.h"
#include "foxess_faults.h"
#include <algorithm>
#include <cmath>
#include <cctype>
namespace esphome::foxess_gateway {
namespace {
// Python round uses ties-to-even (not C++ round's ties-away-from-zero).
double rounded(double value, double scale) { return std::nearbyint(value * scale) / scale; }
int32_t signed_word(uint16_t value) { return value < 32768 ? value : int32_t(value) - 65536; }
}
const char *operating_state_name(uint16_t code) { return code == 2 ? "standby" : code == 4 ? "running" : "unknown"; }
bool decode_telemetry(const uint8_t *p, size_t length, const std::string &model, FoxessTelemetry &out) {
  if (length != 238) return false;
  out = {};
  for (size_t i = 0; i < out.raw.size(); ++i) out.raw[i] = (uint16_t(p[2*i]) << 8) | p[2*i+1];
  auto word = [&](size_t offset) { return out.raw[offset/2]; };
  auto energy = [&](size_t offset) { return rounded(((uint32_t(word(offset+2)) << 16) | word(offset)) / 128.0, 1000); };
  out.ac_power_w = signed_word(word(6)); out.export_power_w = -signed_word(word(2));
  out.ac_voltage_v = rounded(word(12)/32.0,1000);
  out.ac_current_a = rounded(word(14)/512.0,1000); out.ac_frequency_hz = rounded(word(16)/128.0,1000);
  std::string normalized = model;
  std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) { return c == '_' ? '-' : std::toupper(c); });
  bool four = normalized.find("Q1-") != std::string::npos || normalized.rfind("Q1",0) == 0 || normalized.find("-Q1") != std::string::npos || word(156) >= 4;
  for (size_t i = 0; i < 4; ++i) {
    size_t off = 36 + i*6;
    out.pv_voltage_v[i] = rounded(word(off)/256.0,1000);
    out.pv_current_a[i] = rounded(word(off+2)/512.0,1000);
    out.pv_power_w[i] = word(off+4);
    if (i >= 2 && (out.pv_voltage_v[i] || out.pv_current_a[i] || out.pv_power_w[i])) four = true;
  }
  out.pv_count = four ? 4 : 2;
  for (size_t i = 0; i < out.pv_count; ++i) out.pv_total_w += out.pv_power_w[i];
  out.temperature_c = rounded(signed_word(word(62))/32.0,100);
  out.generation_kwh = energy(70); out.export_total_kwh = energy(74);
  out.operating_state = word(154); out.sequence = word(66);
  if (supports_ac_fault_history(model)) for (size_t off = 98; off <= 106; off += 2) out.fault_active |= word(off) != 0;
  return true;
}
}
