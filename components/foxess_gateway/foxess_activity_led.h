#pragma once

#include "esphome/core/defines.h"

#ifdef USE_FOXESS_ACTIVITY_LED
#include "esphome/components/light/light_state.h"
#include <algorithm>

namespace esphome::foxess_gateway {

class FoxessActivityLed {
 public:
  void configure(light::LightState *led, uint32_t flash_ms) {
    led_ = led;
    flash_ms_ = flash_ms;
  }

  void start() {
    if (led_ != nullptr) turn_off();
  }

  void update(uint32_t now, uint32_t decoded_frames, uint32_t rejected_frames) {
    if (led_ == nullptr) return;

    // Bound the backlog so sustained traffic cannot leave minutes of delayed flashes.
    pending_decoded_ += std::min(decoded_frames - decoded_frames_, MAX_PENDING - pending_decoded_);
    pending_rejected_ += std::min(rejected_frames - rejected_frames_, MAX_PENDING - pending_rejected_);
    decoded_frames_ = decoded_frames;
    rejected_frames_ = rejected_frames;

    if (now - step_started_ms_ < step_duration_ms_) return;
    if (flashing_) {
      turn_off();
      flashing_ = false;
      step_started_ms_ = now;
      step_duration_ms_ = OFF_GAP_MS;
      return;
    }
    if (pending_rejected_ == 0 && pending_decoded_ == 0) {
      step_duration_ms_ = 0;
      return;
    }

    const bool rejected = pending_rejected_ != 0;
    if (rejected) --pending_rejected_;
    else --pending_decoded_;

    auto call = led_->turn_on();
    call.set_rgb(rejected ? 1.0f : 0.0f, rejected ? 0.0f : 1.0f, 0.0f);
    apply(call);
    flashing_ = true;
    step_started_ms_ = now;
    step_duration_ms_ = flash_ms_;
  }

 private:
  static void apply(light::LightCall &call) {
    call.set_transition_length_if_supported(0);
    call.set_save(false);
    call.set_publish(false);
    call.perform();
  }

  void turn_off() {
    auto call = led_->turn_off();
    apply(call);
  }

  static constexpr uint32_t MAX_PENDING = 16;
  static constexpr uint32_t OFF_GAP_MS = 50;
  light::LightState *led_{nullptr};
  uint32_t flash_ms_{};
  uint32_t decoded_frames_{};
  uint32_t rejected_frames_{};
  uint32_t pending_decoded_{};
  uint32_t pending_rejected_{};
  uint32_t step_started_ms_{};
  uint32_t step_duration_ms_{};
  bool flashing_{};
};

}  // namespace esphome::foxess_gateway
#endif
