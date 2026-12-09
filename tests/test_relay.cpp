#include "foxess_session.h"
#include "foxess_relay.h"
#include "foxess_event_queue.h"
#include "fixtures/golden.h"
#include "fixtures/relay_startup.h"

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

template<size_t Count>
void replay_startup(const startup::Frame (&frames)[Count], const std::string &serial,
                    const std::string &mesh_role, const std::string &mesh_peer = {}) {
  LiveSessionTable sessions;
  InverterRegistry registry;
  for (uint32_t id : {1U, 2U}) {
    unsigned registrations = 0;
    FoxessSession session(id, {}, [&](const FoxessEvent &event) {
      if (event.type == EventType::REGISTERED) {
        ++registrations;
        sessions.register_session(id, event.inverter.serial);
        registry.reconcile_sessions(sessions.snapshot());
      }
      registry.apply(event);
    });
    RelayPump pump;
    Stream inverter, cloud;
    inverter.chunk = cloud.chunk = 7;
    uint64_t now = 1000 * id;
    for (const auto &frame : frames) {
      auto &sender = frame.from_cloud ? cloud : inverter;
      auto &receiver = frame.from_cloud ? inverter : cloud;
      const std::vector<uint8_t> expected(frame.bytes.begin(), frame.bytes.end());
      sender.incoming.assign(expected.begin(), expected.end());
      receiver.outgoing.clear();
      for (size_t step = 0; step < expected.size() && receiver.outgoing.size() < expected.size(); ++step)
        pump.step(inverter, cloud, ++now, [&](const uint8_t *data, size_t size) {
          assert(session.on_data(data, size, now));
        });
      assert(receiver.outgoing == expected);
    }
    assert(session.parser().crc_errors == 0 && session.step() == 0 && registrations == 1);
    assert(registry.devices().size() == 1);
    const auto &device = registry.devices().at(serial);
    assert(device.latest_last_owner_session == id && device.latest.has_telemetry);
    assert(device.latest.mesh_role == mesh_role && device.latest.mesh_peer_serial == mesh_peer);
    session.disconnect(++now);
    sessions.unregister_session(id);
    registry.reconcile_sessions(sessions.snapshot());
  }
}

int main() {
  using Result = RelayPump::Result;
  using namespace golden;
  replay_startup(startup::issue_68, "TESTM1SERIAL002", "root");
  replay_startup(startup::working_m10300, "TESTM1SERIAL001", "");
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

  const uint8_t startup_payload[] = "\x01\x00\x02\x02\x0f" "TESTM1SERIAL002" "\x05v2.02\x00" "d";
  const uint8_t startup_device[] = {0x2a, 0, 0, 0};
  uint8_t startup[41];
  assert(make_frame(0x7e, startup_device, 0x2b, startup_payload, sizeof(startup_payload) - 1,
                    startup, sizeof(startup)) == sizeof(startup));
  // The alternate layout identifies a relay session regardless of its function byte.
  uint8_t alternate[sizeof(startup)];
  for (unsigned function = 0; function <= UINT8_MAX; ++function) {
    assert(make_frame(0x7e, startup_device, static_cast<uint8_t>(function), startup_payload,
                      sizeof(startup_payload) - 1, alternate, sizeof(alternate)) == sizeof(alternate));
    unsigned registrations = 0;
    FoxessSession session(1, {}, [&](const FoxessEvent &event) {
      assert(event.type == EventType::REGISTERED);
      ++registrations;
    });
    assert(session.on_data(alternate, sizeof(alternate), 1));
    assert(session.inverter().serial == "TESTM1SERIAL002" && registrations == 1);
  }

  // A follower announces its root before it has identified itself.
  InverterRegistry mesh_registry;
  LiveSessionTable mesh_sessions;
  mesh_sessions.register_session(1, "ROOT");
  mesh_registry.reconcile_sessions(mesh_sessions.snapshot());
  unsigned unidentified_telemetry = 0;
  FoxessSession follower(2, {}, [&](const FoxessEvent &event) {
    if (event.type == EventType::REGISTERED) {
      assert(event.inverter.serial == "TESTM1SERIAL002");
      mesh_sessions.register_session(2, event.inverter.serial);
      mesh_registry.reconcile_sessions(mesh_sessions.snapshot());
    }
    if (event.type == EventType::TELEMETRY && event.inverter.serial.empty()) {
      ++unidentified_telemetry;
      assert(!mesh_registry.apply(event));
    } else {
      mesh_registry.apply(event);
    }
  });
  const uint8_t follower_role[] = {1, 5, 1, 2, 4, 'R', 'O', 'O', 'T'};
  uint8_t follower_frame[sizeof(follower_role) + 13];
  make_frame(0x7f, startup_device, 0x30, follower_role, sizeof(follower_role),
             follower_frame, sizeof(follower_frame));
  assert(follower.on_data(follower_frame, sizeof(follower_frame), 1));
  assert(follower.inverter().mesh_role == "follower" && follower.inverter().mesh_peer_serial == "ROOT");
  uint8_t telemetry[251];
  const uint8_t telemetry_device[] = {2, 0, 0, 0};
  make_frame(0x7e, telemetry_device, 0, payload_0, sizeof(payload_0), telemetry, sizeof(telemetry));
  assert(follower.on_data(telemetry, sizeof(telemetry), 2));
  assert(unidentified_telemetry == 1 && mesh_registry.devices().size() == 1);
  assert(!mesh_registry.devices().at("ROOT").latest.has_telemetry);

  assert(follower.on_data(startup, sizeof(startup), 3));
  assert(follower.on_data(telemetry, sizeof(telemetry), 4));
  const auto &follower_state = mesh_registry.devices().at("TESTM1SERIAL002").latest;
  assert(follower_state.has_telemetry && follower_state.mesh_peer_serial == "ROOT");
  assert(!mesh_registry.devices().at("ROOT").latest.has_telemetry);

  FoxessSession local(2, [](const uint8_t *, size_t) { assert(false); return false; },
                      [](const FoxessEvent &) {});
  assert(local.on_data(startup, sizeof(startup), 1));
  assert(local.inverter().serial.empty() && local.step() == 0);

  FoxessSession invalid(3, {}, [](const FoxessEvent &) { assert(false); });
  startup[sizeof(startup) - 3] ^= 1;
  assert(invalid.on_data(startup, sizeof(startup), 1));
  assert(invalid.parser().crc_errors == 1 && invalid.inverter().serial.empty());
  uint8_t bad_payload[sizeof(startup_payload) - 1];
  std::copy(std::begin(startup_payload), std::end(startup_payload) - 1, bad_payload);
  bad_payload[5] = ' ';
  make_frame(0x7e, startup_device, 0x2b, bad_payload, sizeof(bad_payload), startup, sizeof(startup));
  assert(invalid.on_data(startup, sizeof(startup), 2));
  assert(invalid.inverter().serial.empty());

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
