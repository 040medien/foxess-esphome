#include "foxess_event_queue.h"
#include <algorithm>
namespace esphome::foxess_gateway {
bool FoxessEventQueue::push(const FoxessEvent &event) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto critical=[](EventType type) { return type==EventType::REGISTERED || type==EventType::DISCONNECTED; };
  auto erase=[&](size_t index) {
    for (size_t i=index+1;i<size_;++i) events_[i-1]=std::move(events_[i]);
    events_[--size_]={};
  };
  // Move coalesced snapshots to the tail to preserve cross-event ordering.
  if (event.type==EventType::TELEMETRY || event.type==EventType::METADATA || critical(event.type)) {
    for (size_t i=0;i<size_;++i) {
      const auto &old=events_[i];
      if (old.session_id==event.session_id &&
          (old.type==event.type || (critical(old.type) && critical(event.type)))) {
        erase(i); break;  // Superseded snapshots are not counted as lost events.
      }
    }
  }
  size_t ordinary=0;
  for (size_t i=0;i<size_;++i) ordinary+=!critical(events_[i].type);
  if (size_==CAPACITY || (!critical(event.type) && ordinary>=CAPACITY-LIFECYCLE_RESERVE)) {
    size_t victim=0;
    while (victim<size_ && critical(events_[victim].type)) ++victim;
    if (victim==size_ && !critical(event.type)) { ++dropped_; return false; }
    // An unbounded reconnect storm can overflow even lifecycle capacity.
    // Evict the oldest notification; liveness lives in LiveSessionTable, so an
    // evicted REGISTERED/DISCONNECTED cannot corrupt the registry's view.
    if (victim==size_) victim=0;
    erase(victim);
    ++dropped_;  // One actual eviction, never a retry attempt.
  }
  events_[size_++]=event;
  return true;
}
bool FoxessEventQueue::pop(FoxessEvent &event) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!size_) return false;
  event=std::move(events_[0]);
  for (size_t i=1;i<size_;++i) events_[i-1]=std::move(events_[i]);
  events_[--size_]={};
  return true;
}
uint32_t FoxessEventQueue::dropped() const { std::lock_guard<std::mutex> lock(mutex_); return dropped_; }

bool LiveSessionTable::register_session(uint32_t session_id, const std::string &serial, SessionMode mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = live_.find(session_id);
  if (it != live_.end() && it->second.serial == serial && it->second.mode == mode) return true;
  live_.insert_or_assign(session_id, LiveSession{serial, mode});
  ++generation_;
  return true;
}
void LiveSessionTable::set_mode(uint32_t session_id, SessionMode mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = live_.find(session_id);
  if (it != live_.end() && it->second.mode != mode) {
    it->second.mode = mode;
    ++generation_;
  }
}
void LiveSessionTable::unregister_session(uint32_t session_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (live_.erase(session_id)) ++generation_;
}
size_t LiveSessionTable::generation() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return generation_;
}
LiveSessions LiveSessionTable::snapshot() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return live_;
}

const SessionMode *InverterState::session_mode() const {
  const auto owner = live_sessions.find(latest_last_owner_session);
  if (owner != live_sessions.end()) return &owner->second;
  // With no established telemetry owner, report the newest live connection.
  return live_sessions.empty() ? nullptr : &live_sessions.rbegin()->second;
}

bool InverterRegistry::reconcile_sessions(const LiveSessions &active) {
  for (auto &entry : devices_) {
    entry.second.live_sessions.clear();
  }
  bool admitted_all = true;
  for (const auto &session : active) {
    const auto &serial = session.second.serial;
    auto it = devices_.find(serial);
    if (it == devices_.end()) {
      if (devices_.size() >= 16) {
        // Prefer evicting an absent serial. Keep any record with another live session.
        auto victim = std::find_if(devices_.begin(), devices_.end(), [&](const auto &device) {
          return std::none_of(active.begin(), active.end(), [&](const auto &live) {
            return live.second.serial == device.first;
          });
        });
        if (victim == devices_.end()) { admitted_all = false; continue; }
        devices_.erase(victim);
      }
      it = devices_.emplace(serial, InverterState{}).first;
    }
    it->second.live_sessions.emplace(session.first, session.second.mode);
  }
  return admitted_all;
}
bool InverterRegistry::apply(const FoxessEvent &event) {
  const auto &serial=event.inverter.serial;
  if (serial.empty()) return false;
  auto it=devices_.find(serial);
  if (it==devices_.end()) return false;  // Unknown device; it is created on reconcile.
  auto &state=it->second;
  if (event.type==EventType::DISCONNECTED) {
    // Teardown carries no new inverter data. Liveness is managed by the
    // LiveSessionTable (reconciled separately), so apply() ignores teardowns.
    return true;
  }
  // Only a session the table marks live may supply readings. Data from a dead
  // session -- including late data from a superseded connection or data from a
  // session whose registration/teardown was dropped from the queue -- is ignored.
  if (!state.live_sessions.count(event.session_id)) return true;
  // Ownership follows the newest live session while that owner stays healthy.
  // Once the current owner is no longer live, a still-live session reclaims
  // ownership from its next data event; a stale snapshot is never restored
  // merely because a dead session lingers in any table.
  const uint32_t prev_owner = state.latest_last_owner_session;
  const bool owner_live = prev_owner && state.live_sessions.count(prev_owner);
  // While the current owner is live, data from older sessions is ignored.
  if (owner_live && event.session_id < prev_owner)
    return true;
  // The event's session becomes owner when it is a (re)registration, or a
  // newer live session supersedes the owner, or the owner is no longer live
  // and this live session supplies data at least as fresh as the snapshot.
  const bool takeover = prev_owner != event.session_id &&
      event.timestamp_ms >= state.last_event_ms &&
      (event.type==EventType::REGISTERED || event.session_id > prev_owner || !owner_live);
  if (takeover) state.latest_last_owner_session = event.session_id;
  if (state.latest_last_owner_session==event.session_id ||
      (takeover && event.timestamp_ms >= state.last_event_ms)) {
    // A freshly registered replacement connection must not erase existing readings.
    auto previous=state.latest;
    state.latest=event.inverter;
    if (previous.has_telemetry && (!state.latest.has_telemetry || previous.last_telemetry_ms > state.latest.last_telemetry_ms)) {
      state.latest.telemetry=previous.telemetry; state.latest.has_telemetry=true;
      state.latest.last_telemetry_ms=previous.last_telemetry_ms;
    }
    if (state.latest.model.empty()) state.latest.model=previous.model;
    if (state.latest.firmware.empty()) state.latest.firmware=previous.firmware;
    if (state.latest.module.empty()) state.latest.module=previous.module;
    if (state.latest.family.empty()) state.latest.family=previous.family;
    // A replacement connection may not have received mesh metadata yet. An
    // explicit root role, however, must keep its empty peer (clear old parent).
    if (state.latest.mesh_role.empty()) {
      state.latest.mesh_role=previous.mesh_role;
      state.latest.mesh_peer_serial=previous.mesh_peer_serial;
    }
    if (state.latest.last_fault_ms < previous.last_fault_ms) {
      state.latest.last_fault_ms=previous.last_fault_ms;
      state.latest.last_fault_code=previous.last_fault_code;
      state.latest.last_fault_message=previous.last_fault_message;
    }
    state.last_event_ms=event.timestamp_ms;
  }
  return true;
}
void InverterRegistry::update_staleness(uint64_t now,uint64_t timeout_ms) {
  for (auto &entry:devices_) {
    auto &state=entry.second;
    state.stale=!state.latest.has_telemetry || now-state.latest.last_telemetry_ms>=timeout_ms;
  }
}
}
