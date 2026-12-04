#pragma once
#include "foxess_events.h"
#include <array>
#include <mutex>
#include <map>
#include <cstddef>
namespace esphome::foxess_gateway {
// Bounded event transport. Carries data/telemetry/metadata/fault and
// registration *notifications* (for logging) from TLS workers to the main
// loop. It is intentionally lossy under saturation: coalesced snapshots and
// non-critical events may be evicted, and so may lifecycle notifications.
// Liveness is NOT tracked here; see LiveSessionTable, which is authoritative.
class FoxessEventQueue {
 public:
  static constexpr size_t CAPACITY = 12;
  static constexpr size_t LIFECYCLE_RESERVE = 4;
  bool push(const FoxessEvent &event);
  bool pop(FoxessEvent &event);
  uint32_t dropped() const;
 private:
  mutable std::mutex mutex_;
  std::array<FoxessEvent, CAPACITY> events_{};
  size_t size_{};
  uint32_t dropped_{};
};
struct LiveSession {
  LiveSession(const std::string &serial, SessionMode mode = SessionMode::LOCAL) : serial(serial), mode(mode) {}
  LiveSession(const char *serial) : LiveSession(std::string(serial)) {}
  std::string serial;
  SessionMode mode;
};
using LiveSessions = std::map<uint32_t, LiveSession>;

// Authoritative live-session table, updated directly by the owners that know
// when a connection is born or dies (TLS workers, or the test harness). It
// is independent of the lossy event queue: a REGISTERED/DISCONNECTED
// notification that is evicted from the queue can neither add a phantom
// live session nor permanently remove a real one, because liveness is
// recorded here at the actual connect/disconnect transition.
//
// Sized by actual live sessions (a std::map), so it is bounded in practice by
// the TLS server's concurrent-connection limit and never evicts a live
// session to make room. The generation counter lets the main loop reconcile
// the registry only when membership actually changes, avoiding a per-loop copy.
class LiveSessionTable {
 public:
  // Record a live connection. Returns false (and changes nothing) if the
  // table is at its bound and the session is not already present; callers
  // must treat a fresh connection's bound as never exceeded in practice.
  bool register_session(uint32_t session_id, const std::string &serial, SessionMode mode = SessionMode::LOCAL);
  void set_mode(uint32_t session_id, SessionMode mode);
  // Remove a connection at teardown. No-op if it was never registered
  // (e.g. the inverter disconnected before bootstrap completed).
  void unregister_session(uint32_t session_id);
  // Membership changes since the last call; bump-only, cheap to compare.
  size_t generation() const;
  // Copy of the id->serial map, for registry reconciliation.
  LiveSessions snapshot() const;
 private:
  mutable std::mutex mutex_;
  LiveSessions live_{};
  size_t generation_{};
};
struct InverterState {
  InverterSnapshot latest;
  std::map<uint32_t, SessionMode> live_sessions;  // Reconciled from the authoritative table.
  uint64_t last_event_ms{};
  uint32_t latest_last_owner_session{};  // Live session that supplied `latest`.
  bool stale{true};
  const SessionMode *session_mode() const;
};
// Main-loop only, bounded device registry. IP addresses are deliberately absent.
// Liveness is reconciled from the LiveSessionTable (authoritative); data and
// snapshots come from applied events, but only from sessions the table marks live.
class InverterRegistry {
 public:
  bool apply(const FoxessEvent &event);
  void update_staleness(uint64_t now, uint64_t timeout_ms);
  // Rebuild per-serial live-session sets from the table's id->serial map.
  // Returns true if `active` differs from the previously reconciled view.
  bool reconcile_sessions(const LiveSessions &active);
  const std::map<std::string, InverterState> &devices() const { return devices_; }
 private:
  std::map<std::string, InverterState> devices_;
};
}
