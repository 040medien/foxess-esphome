#pragma once
#include "foxess_protocol.h"
#include "foxess_events.h"
namespace esphome::foxess_gateway {
class FoxessSession {
 public:
  using Sender = std::function<bool(const uint8_t *, size_t)>;
  using Sink = std::function<void(const FoxessEvent &)>;
  FoxessSession(uint32_t id, Sender sender, Sink sink) : id_(id), sender_(sender), sink_(sink) {}
  void set_relay_observer() { sender_ = {}; }
  void set_frame_observer(std::function<void(FrameView)> observer) { observer_ = observer; }
  bool on_data(const uint8_t *data, size_t length, uint64_t now_ms);
  bool on_idle(uint64_t now_ms);
  void disconnect(uint64_t now_ms);
  unsigned step() const { return step_; }
  const InverterSnapshot &inverter() const { return inverter_; }
  const FrameParser &parser() const { return parser_; }
 private:
  void on_frame(FrameView frame);
  void emit(EventType type);
  void redecode();
  uint32_t id_;
  Sender sender_;
  Sink sink_;
  std::function<void(FrameView)> observer_;
  FrameParser parser_;
  InverterSnapshot inverter_;
  std::array<uint8_t,238> latest_payload_{};
  uint64_t now_{};
  unsigned step_{};
  uint8_t initial_function_{};
  uint16_t initial_payload_size_{};
  std::array<uint8_t, 4> initial_payload_prefix_{};
  bool saw_initial_frame_{false};
  bool missing_serial_logged_{false};
  bool failed_{false}, previous_fault_{false}, disconnected_{false};
};
}
