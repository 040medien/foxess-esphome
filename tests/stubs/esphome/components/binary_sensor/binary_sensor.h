#pragma once
#include <cstddef>
namespace esphome::binary_sensor {
class BinarySensor {
 public:
  void publish_state(bool value) { state = value; valid = true; ++publish_count; }
  void invalidate_state() { valid = false; ++invalidate_count; }
  bool has_state() const { return valid; }
  bool state{false}, valid{false};
  size_t publish_count{0}, invalidate_count{0};
};
}
