#include "foxess_relay.h"
#include "fixtures/golden.h"

#include <cassert>
#include <deque>
#include <vector>

using namespace esphome::foxess_gateway;

struct Stream : RelayStream {
  std::deque<uint8_t> incoming;
  std::vector<uint8_t> outgoing;
  bool readable{true}, writable{true}, buffered_plaintext{false}, eof{false};
  RelayWait write_needs{RelayWait::NONE}, read_needs{RelayWait::NONE};
  size_t chunk{RelayPump::BUFFER_SIZE}, max_write{RelayPump::BUFFER_SIZE};
  const uint8_t *retry_data{nullptr};
  size_t retry_size{0};

  RelayIo read(uint8_t *data, size_t size) override {
    if (read_needs == RelayWait::WRITE && !writable) return {RelayIoStatus::WANT_WRITE};
    if ((!readable && !buffered_plaintext) || incoming.empty())
      return {eof ? RelayIoStatus::END : RelayIoStatus::WANT_READ};
    const auto count = std::min({size, incoming.size(), chunk});
    for (size_t i = 0; i < count; ++i) {
      data[i] = incoming.front();
      incoming.pop_front();
    }
    return {RelayIoStatus::DATA, count};
  }
  RelayIo write(const uint8_t *data, size_t size) override {
    if (retry_data) assert(data == retry_data && size == retry_size);
    if (!writable || (write_needs == RelayWait::READ && !readable)) {
      retry_data = data;
      retry_size = size;
      return {write_needs == RelayWait::READ ? RelayIoStatus::WANT_READ : RelayIoStatus::WANT_WRITE};
    }
    retry_data = nullptr;
    const auto count = std::min(size, max_write);
    outgoing.insert(outgoing.end(), data, data + count);
    return {RelayIoStatus::DATA, count};
  }
  bool ready(RelayWait wait) const override {
    return wait == RelayWait::NONE || (wait == RelayWait::READ ? readable : writable);
  }
  bool buffered() const override { return buffered_plaintext && !incoming.empty(); }
};

int main() {
  using Result = RelayPump::Result;
  using namespace golden;
  RelayPump pump;
  Stream inverter, cloud;
  std::vector<uint8_t> up(std::begin(reg_48_0), std::end(reg_48_0));
  up.insert(up.end(), std::begin(reg_48_1), std::end(reg_48_1));
  up.insert(up.end(), std::begin(reg_48_2), std::end(reg_48_2));
  std::vector<uint8_t> down(std::begin(ack_48_0), std::end(ack_48_0));
  down.insert(down.end(), std::begin(ack_48_1), std::end(ack_48_1));
  down.insert(down.end(), std::begin(ack_48_2), std::end(ack_48_2));
  for (size_t i = 0; i < 8192; ++i) {
    up.push_back(static_cast<uint8_t>(i * 13));
    down.push_back(static_cast<uint8_t>(i * 17));
  }
  inverter.incoming.assign(up.begin(), up.end());
  cloud.incoming.assign(down.begin(), down.end());
  inverter.chunk = 1001;
  cloud.max_write = 19;
  cloud.writable = false;
  std::vector<uint8_t> observed;
  auto step = [&](int64_t now) {
    return pump.step(inverter, cloud, now, [&](const uint8_t *data, size_t size) {
      observed.insert(observed.end(), data, data + size);
    });
  };
  for (int i = 0; i < 30; ++i) step(i);
  assert(inverter.outgoing == down && cloud.outgoing.empty());
  assert(observed.size() == inverter.chunk);
  assert(pump.cloud_interests().write);
  cloud.writable = true;
  for (int i = 30; i < 1000 && cloud.outgoing.size() < up.size(); ++i) step(i);
  assert(cloud.outgoing == up && observed == up);
  assert(pump.peak() == RelayPump::BUFFER_SIZE);
  inverter.readable = false;
  inverter.buffered_plaintext = true;
  inverter.incoming.push_back(3);
  assert(step(1001) == Result::PROGRESS);
  assert(step(1002) == Result::PROGRESS && cloud.outgoing.back() == 3);
  inverter.readable = true;
  inverter.eof = true;
  assert(step(1003) == Result::END);

  RelayPump stalled;
  Stream a, b;
  auto ignore = [](const uint8_t *, size_t) {};
  a.incoming = {1, 2, 3};
  b.write_needs = RelayWait::READ;
  b.readable = false;
  assert(stalled.step(a, b, 0, ignore) == Result::PROGRESS);
  assert(stalled.step(a, b, 1, ignore) == Result::WAIT);
  assert(stalled.cloud_interests().read && !stalled.cloud_interests().write);
  b.readable = true;
  b.max_write = 1;
  assert(stalled.step(a, b, RelayPump::STALL_US - 1, ignore) == Result::PROGRESS);
  b.readable = false;
  b.incoming = {4};
  assert(stalled.step(a, b, RelayPump::STALL_US, ignore) == Result::WAIT);
  assert(stalled.step(a, b, 2 * RelayPump::STALL_US - 1, ignore) == Result::STALLED);

  RelayPump cross_read;
  Stream c, d;
  c.read_needs = RelayWait::WRITE;
  c.writable = false;
  c.incoming = {9};
  assert(cross_read.step(c, d, 0, ignore) == Result::WAIT);
  assert(cross_read.inverter_interests().write && !cross_read.inverter_interests().read);
  c.writable = true;
  assert(cross_read.step(c, d, 1, ignore) == Result::PROGRESS);
  assert(cross_read.step(c, d, 2, ignore) == Result::PROGRESS);
  assert(d.outgoing == std::vector<uint8_t>{9});

  RelayRequest request;
  assert(!RelayRequest::enabled(request.get()));
  request.set(true);
  const auto initial_on = request.get();
  request.set(true);
  assert(request.get() == initial_on);
  request.set(false);
  assert(!RelayRequest::enabled(request.get()));
  request.set(true);
  assert(RelayRequest::enabled(request.get()) && request.get() != initial_on);
  RelayRetry retry(2000000, 10000000);
  assert(!retry.reconnect(311999999, true, 0));
  assert(retry.reconnect(312000000, true, 0));
  RelayRetry offline(0, 0);
  assert(!offline.reconnect(300000000, false, 0));
  assert(!offline.reconnect(330000000, false, 0));
  assert(!offline.reconnect(360000000, true, 1000000));
  assert(!offline.reconnect(360999999, true, 0));
  assert(offline.reconnect(361000000, true, 0));
}
