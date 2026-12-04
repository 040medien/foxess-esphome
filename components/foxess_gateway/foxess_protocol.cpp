#include "foxess_protocol.h"
#include <cstring>
namespace esphome::foxess_gateway {
uint16_t crc16(const uint8_t *data, size_t length) {
  uint16_t crc = 0xffff;
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
  }
  return crc;
}
size_t make_frame(uint8_t family, const uint8_t *device, uint8_t function,
                  const uint8_t *payload, size_t length, uint8_t *out, size_t capacity) {
  if ((family != 0x7e && family != 0x7f) || length > MAX_FRAME - 13 || capacity < length + 13) return 0;
  out[0] = out[1] = family;
  std::memcpy(out + 2, device, 4);
  out[6] = function; out[7] = length >> 8; out[8] = length;
  if (length) std::memcpy(out + 9, payload, length);
  auto crc = crc16(out + 2, length + 7);
  out[length + 9] = crc; out[length + 10] = crc >> 8;
  out[length + 11] = out[length + 12] = family == 0x7e ? 0xe7 : 0xf7;
  return length + 13;
}
void FrameParser::consume(size_t count) {
  used_ -= count;
  std::memmove(buffer_.data(), buffer_.data() + count, used_);
}
void FrameParser::drain(const std::function<void(FrameView)> &handler) {
  while (used_ >= 2) {
    if ((buffer_[0] != 0x7e && buffer_[0] != 0x7f) || buffer_[1] != buffer_[0]) { consume(1); continue; }
    if (used_ < 9) return;
    size_t length = (size_t(buffer_[7]) << 8) + buffer_[8] + 13;
    if (length > MAX_FRAME) { ++malformed; consume(1); continue; }
    if (used_ < length) return;
    uint8_t end = buffer_[0] == 0x7e ? 0xe7 : 0xf7;
    if (buffer_[length - 1] != end || buffer_[length - 2] != end) { ++malformed; consume(1); continue; }
    uint16_t crc = buffer_[length - 4] | (uint16_t(buffer_[length - 3]) << 8);
    if (crc != crc16(buffer_.data() + 2, length - 6)) { ++crc_errors; consume(1); continue; }
    ++frames;
    handler({buffer_.data(), length});
    consume(length);
  }
}
void FrameParser::expire(uint64_t now_ms, const std::function<void(FrameView)> &handler) {
  if (!used_ || now_ms - last_progress_ms_ < INCOMPLETE_TIMEOUT_MS) return;
  // Only abandon an incomplete candidate after a receive-progress timeout.
  // Before then, even a valid embedded frame may simply be outer-frame payload.
  ++malformed;
  for (size_t i=1; i+13<=used_; ++i) {
    const auto *p=buffer_.data()+i;
    if ((p[0]!=0x7e && p[0]!=0x7f) || p[0]!=p[1]) continue;
    size_t n=(size_t(p[7])<<8)+p[8]+13;
    if (n>MAX_FRAME || n>used_-i) continue;
    uint8_t end=p[0]==0x7e ? 0xe7 : 0xf7;
    if (p[n-1]!=end || p[n-2]!=end) continue;
    if (crc16(p+2,n-6)!=(p[n-4] | (uint16_t(p[n-3])<<8))) continue;
    consume(i);
    last_progress_ms_=now_ms;
    drain(handler);
    return;
  }
  used_=0;
  last_progress_ms_=now_ms;
}
void FrameParser::feed(const uint8_t *data, size_t length, const std::function<void(FrameView)> &handler, uint64_t now_ms) {
  expire(now_ms,handler);
  if (length) last_progress_ms_=now_ms;
  for (size_t i = 0; i < length; ++i) {
    buffer_[used_++] = data[i];
    drain(handler);
  }
}
}
