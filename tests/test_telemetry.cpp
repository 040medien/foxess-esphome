#include "foxess_telemetry.h"
#include "fixtures/golden.h"
#include <cassert>
#include <cmath>
#include <vector>
using namespace esphome::foxess_gateway;
int main() {
  for (auto c:golden::cases) {
    FoxessTelemetry t; assert(decode_telemetry(c.payload,238,c.model,t));
    std::vector<double> actual={double(t.ac_power_w),double(t.export_power_w),t.ac_voltage_v,t.ac_current_a,t.ac_frequency_hz,double(t.pv_total_w),t.temperature_c,t.generation_kwh,t.export_total_kwh,double(t.operating_state),double(t.sequence),double(t.fault_active),double(t.pv_count)};
    for (size_t i=0;i<4;++i) { actual.push_back(i<t.pv_count?t.pv_voltage_v[i]:0); actual.push_back(i<t.pv_count?t.pv_current_a[i]:0); actual.push_back(i<t.pv_count?t.pv_power_w[i]:0); }
    for (size_t i=0;i<actual.size();++i) assert(std::abs(actual[i]-c.expected[i])<0.000001);
    for (size_t i=0;i<119;++i) assert(t.raw[i]==(uint16_t(c.payload[i*2])<<8 | c.payload[i*2+1]));
  }
  uint8_t p[238]{}; p[6]=0x80; p[62]=0xff; p[63]=0xff;
  FoxessTelemetry t; assert(decode_telemetry(p,238,"M1",t)); assert(t.ac_power_w==-32768 && t.temperature_c==-0.03);
  assert(!decode_telemetry(p,237,"M1",t));
}
