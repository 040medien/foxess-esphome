#pragma once

#include "esphome/core/defines.h"

#ifdef USE_FOXESS_MQTT_DISCOVERY
#include "foxess_event_queue.h"

namespace esphome::time { class RealTimeClock; }

namespace esphome::foxess_gateway {

class FoxessMqttDiscovery {
 public:
  void configure(const std::string &topic_prefix, const std::string &discovery_prefix, bool retain, uint32_t expire_after);
  void set_device_name(const std::string &serial, const std::string &name) { names_[serial] = name; }
  void set_time_source(time::RealTimeClock *clock) { clock_ = clock; }
  void update(const InverterRegistry &registry, uint64_t now_ms);

 private:
  struct Published {
    std::string model, firmware, module, fault_timestamp;
    uint64_t event_ms{}, fault_ms{};
    uint8_t pv_count{};
    bool available{};
    bool announced{};
    bool availability_sent{};
    bool state_sent{};
  };

  bool publish_gateway() const;
  bool publish_discovery(const InverterSnapshot &inverter, uint8_t pv_count) const;
  bool publish_state(const InverterSnapshot &inverter, const std::string &fault_timestamp) const;

  std::string topic_prefix_, discovery_prefix_;
  std::map<std::string, std::string> names_;
  std::map<std::string, Published> published_;
  time::RealTimeClock *clock_{nullptr};
  uint64_t next_update_ms_{};
  uint32_t expire_after_{};
  bool retain_{true};
  bool gateway_announced_{};
};

}
#endif
