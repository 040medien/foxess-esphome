#pragma once
#include <cstddef>
#include <string>
namespace esphome::text_sensor {
class TextSensor {
 public:
  void publish_state(const std::string &value) { state = value; ++publish_count; }
  std::string state;
  size_t publish_count{0};
};
}
