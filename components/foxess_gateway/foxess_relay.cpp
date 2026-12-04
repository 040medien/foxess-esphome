#include "foxess_relay.h"

namespace esphome::foxess_gateway {

RelayWait RelayPump::retry(RelayIoStatus status) {
  if (status == RelayIoStatus::WANT_READ) return RelayWait::READ;
  if (status == RelayIoStatus::WANT_WRITE) return RelayWait::WRITE;
  return RelayWait::NONE;
}

RelayPump::Interests RelayPump::interests(const Direction &incoming, const Direction &outgoing) {
  const bool can_write = may_write(incoming, outgoing);
  const bool can_read = may_read(incoming, outgoing);
  return {
    (can_read && incoming.read_wait != RelayWait::WRITE) || (can_write && outgoing.write_wait == RelayWait::READ),
    (can_read && incoming.read_wait == RelayWait::WRITE) || (can_write && outgoing.write_wait != RelayWait::READ)
  };
}

bool RelayPump::write(RelayStream &destination, Direction &dir, int64_t now_us, bool &progress) {
  if (dir.empty() || !(destination.ready(dir.write_wait) ||
                       (dir.write_wait == RelayWait::READ && destination.buffered()))) return true;
  // Until TLS accepts bytes, neither the pointer nor its length can change.
  const auto io = destination.write(dir.bytes.data() + dir.sent, dir.length - dir.sent);
  if (io.status == RelayIoStatus::END) return false;
  dir.write_wait = retry(io.status);
  if (io.status == RelayIoStatus::DATA) {
    dir.sent += io.size;
    dir.last_progress = now_us;
    progress = true;
  }
  return true;
}

}  // namespace esphome::foxess_gateway
