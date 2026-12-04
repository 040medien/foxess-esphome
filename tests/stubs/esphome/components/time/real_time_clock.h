#pragma once
#include <cstdint>
namespace esphome::time {
struct ESPTime {
  uint32_t timestamp{0};
  bool is_valid() const { return timestamp >= 1700000000; }
};
class RealTimeClock {
 public:
  ESPTime now() const { return current; }
  ESPTime current;
};
}
