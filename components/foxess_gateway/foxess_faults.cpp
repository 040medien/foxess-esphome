#include "foxess_faults.h"
#include <cctype>
#include <cstdio>
namespace esphome::foxess_gateway {
bool supports_ac_fault_history(const std::string &model) {
  auto pos = model.find_first_not_of(" \t\r\n");
  return pos != std::string::npos && pos + 1 < model.size() && std::toupper(static_cast<unsigned char>(model[pos])) == 'M' && model[pos+1] == '1';
}
const char *fault_name(unsigned code) {
  static const char *pv[] = {"PV1 Internal Short-Circuit", "PV1 Low Input Voltage", "PV1 Over Voltage", "PV1 Over Current", "PV2 Internal Short-Circuit", "PV2 Low Input Voltage", "PV2 Over Voltage", "PV2 Over Current", "PV3 Internal Short-Circuit", "PV3 Low Input Voltage", "PV3 Over Voltage", "PV3 Over Current", "PV4 Internal Short-Circuit", "PV4 Low Input Voltage", "PV4 Over Voltage", "PV4 Over Current"};
  static const char *ac[] = {"Inverter bridge is asymmetrical", "Voltage at both ends of relay is not equal", "High or Low Voltage Ride Through", "Remote Switch", "Lost AC", "BUS Over Voltage", "GFDI", "AC Under Temperature", "AC Over Temperature", "AC Under Frequency", "AC Over Frequency", "AC Under Voltage", "AC Over Voltage", "AC Over Current"};
  if (code >= 4147 && code <= 4160) return ac[code-4147];
  for (unsigned i=0; i<4; ++i) if (code >= 4029+i*32 && code <= 4032+i*32) return pv[i*4+code-(4029+i*32)];
  return nullptr;
}
std::string fault_code_for(const FoxessTelemetry &t) {
  uint16_t newest = 0;
  for (size_t off=100; off<=106; off+=2) if (t.raw[off/2]) newest = t.raw[off/2];
  char raw[32];
  if (!newest) {
    if (!t.raw[49]) return {};
    std::snprintf(raw,sizeof(raw),"raw:offset98=%04X",t.raw[49]); return raw;
  }
  if (newest & 0xc000) { std::snprintf(raw,sizeof(raw),"raw:%04X",newest); return raw; }
  std::string result;
  for (int bit=13; bit>=0; --bit) if (newest & (1u<<bit)) {
    if (!result.empty()) result += ',';
    result += std::to_string(4160-bit);
  }
  return result;
}
std::string fault_message_for(const std::string &codes) {
  if (codes.empty()) return {};
  if (codes.rfind("raw:",0)==0) return "Unknown fault ("+codes+")";
  std::string result;
  size_t start=0;
  while (start < codes.size()) {
    size_t end=codes.find(',',start);
    std::string code=codes.substr(start,end-start);
    unsigned value=0;
    for (char c:code) if (c>='0' && c<='9') value=value*10+c-'0';
    if (!result.empty()) result += ", ";
    const char *name=fault_name(value);
    result += name ? name : "Unknown "+code;
    if (end==std::string::npos) break;
    start=end+1;
  }
  return result;
}
}
