#pragma once
#include <cmath>
#include <cstddef>
namespace esphome::sensor {
class Sensor {
 public:
  void publish_state(float value) { state = value; ++publish_count; }
  float state{NAN};
  size_t publish_count{0};
};
}
