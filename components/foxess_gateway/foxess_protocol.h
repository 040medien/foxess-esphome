#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
namespace esphome::foxess_gateway {
constexpr size_t MAX_FRAME = 4096;
struct FrameView {
  const uint8_t *raw;
  size_t size;
  const uint8_t *device() const { return raw + 2; }
  uint8_t family() const { return raw[0]; }
  uint8_t function() const { return raw[6]; }
  const uint8_t *payload() const { return raw + 9; }
  size_t payload_size() const { return size - 13; }
};
uint16_t crc16(const uint8_t *data, size_t length);
size_t make_frame(uint8_t family, const uint8_t *device, uint8_t function,
                  const uint8_t *payload, size_t length, uint8_t *out, size_t capacity);
// Views are valid only during the callback. Parser is owned by one session/task.
class FrameParser {
 public:
  static constexpr uint64_t INCOMPLETE_TIMEOUT_MS = 15000;
  void feed(const uint8_t *data, size_t length, const std::function<void(FrameView)> &handler, uint64_t now_ms = 0);
  void expire(uint64_t now_ms, const std::function<void(FrameView)> &handler);
  uint32_t frames{0}, crc_errors{0}, malformed{0};
 private:
  void consume(size_t count);
  void drain(const std::function<void(FrameView)> &handler);
  std::array<uint8_t, MAX_FRAME> buffer_{};
  size_t used_{0};
  uint64_t last_progress_ms_{0};
};
}
