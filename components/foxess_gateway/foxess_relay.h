#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace esphome::foxess_gateway {

// The low bit is the requested mode. The rest changes on each real transition,
// so a worker can detect OFF followed by ON even between readiness checks.
class RelayRequest {
 public:
  uint32_t get() const { return state_.load(); }
  static bool enabled(uint32_t state) { return state & 1; }
  // The main loop is the only writer.
  void set(bool enabled) {
    const auto state = get();
    if (RelayRequest::enabled(state) != enabled) state_.store(state + 1);
  }

 private:
  std::atomic<uint32_t> state_{0};
};

class RelayRetry {
 public:
  RelayRetry(int64_t now_us, uint32_t jitter_us) : due_(now_us + 300000000 + jitter_us) {}
  bool due(int64_t now_us) const { return now_us >= due_; }
  bool reconnect(int64_t now_us, bool sta_available, uint32_t recovery_jitter_us) {
    if (now_us < due_) return false;
    if (!sta_available) {
      deferred_ = true;
      return false;
    }
    if (deferred_) {
      deferred_ = false;
      due_ = now_us + recovery_jitter_us;
    }
    return now_us >= due_;
  }

 private:
  int64_t due_;
  bool deferred_{false};
};

enum class RelayWait { NONE, READ, WRITE };
enum class RelayIoStatus { DATA, WANT_READ, WANT_WRITE, END };
struct RelayIo {
  RelayIoStatus status;
  size_t size{0};
};

class RelayStream {
 public:
  virtual RelayIo read(uint8_t *data, size_t size) = 0;
  virtual RelayIo write(const uint8_t *data, size_t size) = 0;
  virtual bool ready(RelayWait wait) const = 0;
  virtual bool buffered() const = 0;
 protected:
  ~RelayStream() = default;
};

class RelayPump {
 public:
  static constexpr size_t BUFFER_SIZE = 2048;
  static constexpr int64_t STALL_US = 15000000;
  enum class Result { WAIT, PROGRESS, END, STALLED };
  struct Interests { bool read, write; };

  template<typename Observe>
  Result step(RelayStream &inverter, RelayStream &cloud, int64_t now_us, Observe observe) {
    if (up_.stalled(now_us) || down_.stalled(now_us)) return Result::STALLED;
    bool progress = false;
    if ((may_write(down_, up_) && !write(cloud, up_, now_us, progress)) ||
        (may_write(up_, down_) && !write(inverter, down_, now_us, progress))) return Result::END;
    if (may_read(up_, down_) && !read(inverter, up_, now_us, progress, observe)) return Result::END;
    if (may_read(down_, up_) &&
        !read(cloud, down_, now_us, progress, [](const uint8_t *, size_t) {})) return Result::END;
    return progress ? Result::PROGRESS : Result::WAIT;
  }

  Interests inverter_interests() const { return interests(up_, down_); }
  Interests cloud_interests() const { return interests(down_, up_); }
  bool pending() const { return !up_.empty() || !down_.empty(); }
  size_t peak() const { return peak_; }

 private:
  struct Direction {
    std::array<uint8_t, BUFFER_SIZE> bytes;
    size_t sent{0}, length{0};
    int64_t last_progress{0};
    RelayWait read_wait{RelayWait::NONE}, write_wait{RelayWait::NONE};
    bool empty() const { return sent == length; }
    bool stalled(int64_t now_us) const { return !empty() && now_us - last_progress >= STALL_US; }
  };

  // A read waiting to send TLS control data finishes before a new write.
  // An existing application write retains its retry span and goes first.
  static bool may_write(const Direction &incoming, const Direction &outgoing) {
    return !outgoing.empty() && (incoming.read_wait != RelayWait::WRITE || outgoing.write_wait != RelayWait::NONE);
  }
  static bool may_read(const Direction &incoming, const Direction &outgoing) {
    return incoming.empty() && (outgoing.empty() ||
           (outgoing.write_wait != RelayWait::READ &&
            !(incoming.read_wait == RelayWait::WRITE && outgoing.write_wait == RelayWait::WRITE)));
  }
  static RelayWait retry(RelayIoStatus status);
  static Interests interests(const Direction &incoming, const Direction &outgoing);
  static bool write(RelayStream &destination, Direction &dir, int64_t now_us, bool &progress);

  template<typename Observe>
  bool read(RelayStream &source, Direction &dir, int64_t now_us, bool &progress, Observe observe) {
    if (!dir.empty() || !(source.ready(dir.read_wait) ||
                         (dir.read_wait == RelayWait::READ && source.buffered()))) return true;
    const auto io = source.read(dir.bytes.data(), dir.bytes.size());
    if (io.status == RelayIoStatus::END) return false;
    dir.read_wait = retry(io.status);
    if (io.status == RelayIoStatus::DATA) {
      dir.sent = 0;
      dir.length = io.size;
      dir.last_progress = now_us;
      peak_ = std::max(peak_, io.size);
      observe(dir.bytes.data(), io.size);
      progress = true;
    }
    return true;
  }

  Direction up_, down_;
  size_t peak_{0};
};

}  // namespace esphome::foxess_gateway
