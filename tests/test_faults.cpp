#include "foxess_faults.h"
#include "fixtures/golden.h"
#include <cassert>
using namespace esphome::foxess_gateway;
int main() {
  FoxessTelemetry t;
  for (auto c:golden::cases) {
    assert(decode_telemetry(c.payload,238,c.model,t));
    assert(fault_code_for(t)==c.fault_code);
    assert(fault_message_for(fault_code_for(t))==c.fault_message);
  }
  t={};
  assert(supports_ac_fault_history(" m1-800-E ") && !supports_ac_fault_history("Q1-2000-E"));
  assert(fault_code_for(t).empty());
  t.raw[50]=4; assert(fault_code_for(t)=="4158");
  t.raw[53]=0x18; assert(fault_code_for(t)=="4156,4157");
  assert(fault_message_for(fault_code_for(t))=="AC Under Frequency, AC Over Frequency");
  t.raw[53]=0x8000; assert(fault_code_for(t)=="raw:8000");
  t={}; t.raw[49]=0xab; assert(fault_code_for(t)=="raw:offset98=00AB");
  assert(fault_message_for("raw:8000")=="Unknown fault (raw:8000)");
  assert(std::string(fault_name(4128))=="PV4 Over Current");
  uint8_t p[238]{}; p[100]=0xff; p[101]=0xff;
  decode_telemetry(p,238,"Q1-2000-E",t); assert(!t.fault_active);
  decode_telemetry(p,238,"M1-800-E",t); assert(t.fault_active);
}
