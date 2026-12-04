#pragma once
#include <string>
#include "foxess_telemetry.h"
namespace esphome::foxess_gateway {
bool supports_ac_fault_history(const std::string &model);
std::string fault_code_for(const FoxessTelemetry &telemetry);
std::string fault_message_for(const std::string &codes);
const char *fault_name(unsigned code);
}
