#include "foxess_event_queue.h"
#include <cassert>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <thread>
using namespace esphome::foxess_gateway;

// Mirrors the production pipeline: workers update a LiveSessionTable and push
// events to the queue; the main loop reconciles liveness when generation
// changes, then pops and applies events.  No per-loop map copy.
struct Pipeline {
  FoxessEventQueue queue;
  LiveSessionTable live_sessions;
  InverterRegistry registry;
  size_t reconciled_generation_{0};
  void register_session(uint32_t id, const char *serial) {
    live_sessions.register_session(id, serial);
  }
  void unregister_session(uint32_t id) {
    live_sessions.unregister_session(id);
  }
  void deliver(const FoxessEvent &event) {
    if (!queue.push(event)) throw std::runtime_error("bounded enqueue rejected an event");
  }
  void reconcile() {
    const size_t gen = live_sessions.generation();
    if (gen != reconciled_generation_) {
      registry.reconcile_sessions(live_sessions.snapshot());
      reconciled_generation_ = gen;
    }
  }
  void drain() {
    FoxessEvent event;
    reconcile();  // Liveness from table before applying events.
    while (queue.pop(event)) registry.apply(event);
  }
};

static FoxessEvent make_telemacy(uint32_t session_id, const char *serial, uint64_t ts, long ac_power_w) {
  FoxessEvent e;
  e.type = EventType::TELEMETRY;
  e.session_id = session_id;
  e.inverter.serial = serial;
  e.timestamp_ms = ts;
  e.inverter.has_telemetry = true;
  e.inverter.last_telemetry_ms = ts;
  e.inverter.telemetry.ac_power_w = ac_power_w;
  return e;
}

int main() {
  Pipeline p;
  FoxessEvent a; a.session_id=1; a.inverter.serial="A"; a.timestamp_ms=1; a.type=EventType::REGISTERED;
  auto b=a; b.session_id=2; b.inverter.serial="B";
  p.register_session(1,"A"); p.register_session(2,"B");
  p.deliver(a); p.deliver(b); p.drain();

  a.type=EventType::TELEMETRY; a.inverter.has_telemetry=true;
  for(int i=0;i<100;++i) { a.timestamp_ms=100+i; a.inverter.last_telemetry_ms=a.timestamp_ms; p.deliver(a); }
  p.drain();
  assert(!p.queue.pop(a));
  p.registry.update_staleness(200,300); assert(!p.registry.devices().at("A").stale);
  a.type=EventType::DISCONNECTED; a.timestamp_ms=201; p.deliver(a);
  p.unregister_session(1); p.drain();
  assert(p.registry.devices().at("A").live_sessions.empty());
  assert(p.registry.devices().at("B").live_sessions.count(2));
  // Reconnect without telemetry retains previous valid readings.
  a.session_id=3; a.type=EventType::REGISTERED; a.timestamp_ms=202; a.inverter.has_telemetry=false;
  p.register_session(3,"A"); p.deliver(a); p.drain();
  assert(p.registry.devices().at("A").latest.has_telemetry);
  p.registry.update_staleness(500,300); assert(p.registry.devices().at("A").stale);
  // Finding 1: a newer live session owns the snapshot; late data and teardown
  // from the older (now disconnected) session cannot displace it.
  a.type=EventType::METADATA; a.inverter.model="M1-800-E"; a.timestamp_ms=203; p.deliver(a);
  FoxessEvent reg4; reg4.type=EventType::REGISTERED; reg4.session_id=4; reg4.inverter.serial="A"; reg4.timestamp_ms=205;
  p.register_session(4,"A"); p.deliver(reg4);
  auto replacement=a; replacement.session_id=4; replacement.timestamp_ms=210;
  replacement.type=EventType::TELEMETRY; replacement.inverter.model="Q1-2000-E";
  replacement.inverter.has_telemetry=true; replacement.inverter.last_telemetry_ms=210;
  replacement.inverter.telemetry.pv_count=4; p.deliver(replacement);
  a.timestamp_ms=220; p.deliver(a);
  FoxessEvent d3; d3.type=EventType::DISCONNECTED; d3.session_id=3; d3.inverter.serial="A"; d3.timestamp_ms=230;
  p.deliver(d3); p.unregister_session(3); p.drain();
  assert(p.registry.devices().at("A").latest.model=="Q1-2000-E");
  assert(p.registry.devices().at("A").latest.telemetry.pv_count==4);
  assert(p.registry.devices().at("A").latest_last_owner_session==4);
  assert(p.registry.devices().at("A").live_sessions.count(4)==1);
  assert(!p.registry.devices().at("A").live_sessions.count(3));

  // Finding 5: metadata bursts coalesce per session; lifecycle (re)registrations
  // keep their reserved slots, so ordinary overflow drops but reconnects never do.
  auto notification=b; notification.type=EventType::METADATA;
  for(int i=0;i<100;++i) { notification.timestamp_ms=i; p.deliver(notification); }
  p.drain();
  assert(p.registry.devices().at("B").last_event_ms==99);
  assert(!p.queue.pop(notification));
  assert(p.queue.dropped()==0);
  for(size_t i=0;i<FoxessEventQueue::CAPACITY-FoxessEventQueue::LIFECYCLE_RESERVE;++i) {
    notification.session_id=100+i; p.deliver(notification);
  }
  notification.session_id=200; p.deliver(notification); p.drain();
  assert(p.queue.dropped()==1);
  for(uint32_t i=1;i<=4;++i) { b.session_id=i; p.deliver(b); }
  p.drain();
  assert(p.queue.dropped()==1);  // Reserved slots did not evict ordinary events.
  // Overflowing reconnect notifications may be evicted, but connectivity cannot stick.
  b.type=EventType::DISCONNECTED; b.session_id=1; p.deliver(b); p.drain();
  // Liveness comes from the table, not the queue.
  assert(!p.live_sessions.snapshot().count(1));
  assert(!p.registry.devices().at("B").live_sessions.count(1));

  // All-critical saturation has exact loss accounting, not retry counts.
  FoxessEventQueue full;
  for(uint32_t i=0;i<FoxessEventQueue::CAPACITY+3;++i) {
    FoxessEvent e; e.type=EventType::DISCONNECTED; e.session_id=i; e.inverter.serial="SAT";
    full.push(e);
  }
  assert(full.dropped()==3);

  // Ownership fallback: when the newest registered session for a serial
  // disconnects, a surviving older session reclaims ownership from its next
  // fresh, valid telemetry event.
  Pipeline fallback;
  FoxessEvent s10; s10.type=EventType::REGISTERED; s10.session_id=10; s10.inverter.serial="INV"; s10.timestamp_ms=5;
  FoxessEvent s11; s11.type=EventType::REGISTERED; s11.session_id=11; s11.inverter.serial="INV"; s11.timestamp_ms=6;
  fallback.register_session(10,"INV"); fallback.register_session(11,"INV");
  fallback.deliver(s10); fallback.deliver(s11);
  fallback.deliver(make_telemacy(10,"INV",100,1000));
  fallback.deliver(make_telemacy(11,"INV",110,1100));
  FoxessEvent d11; d11.type=EventType::DISCONNECTED; d11.session_id=11; d11.inverter.serial="INV"; d11.timestamp_ms=115;
  fallback.deliver(d11);
  fallback.unregister_session(11);
  fallback.deliver(make_telemacy(10,"INV",130,1200)); fallback.drain();
  const auto &fstate = fallback.registry.devices().at("INV");
  assert(fstate.latest_last_owner_session==10);
  assert(fstate.live_sessions.count(10)==1);
  assert(fstate.live_sessions.count(11)==0);
  assert(fstate.latest.last_telemetry_ms==130);
  assert(fstate.latest.telemetry.ac_power_w==1200);

  // Evicted registration: a session never registered in the table is not live;
  // its telemetry is rejected until it registers.
  Pipeline stale;
  FoxessEvent s10b; s10b.type=EventType::REGISTERED; s10b.session_id=10; s10b.inverter.serial="STORM"; s10b.timestamp_ms=1000;
  stale.register_session(10,"STORM");
  stale.deliver(s10b);
  stale.deliver(make_telemacy(10,"STORM",1000,1200)); stale.drain();
  const auto &sstate = stale.registry.devices().at("STORM");
  assert(sstate.latest_last_owner_session==10);
  assert(sstate.live_sessions.count(10)==1);
  assert(sstate.latest.last_telemetry_ms==1000);
  // Session 11 never registered, so it is not live; its telemetry is rejected.
  assert(sstate.live_sessions.count(11)==0);
  stale.deliver(make_telemacy(11,"STORM",2000,9999)); stale.drain();
  assert(sstate.latest.last_telemetry_ms==1000);  // Unchanged: 11 is not live.
  // Once 11 registers it is admitted, and (being newer) it takes over ownership.
  FoxessEvent s11b; s11b.type=EventType::REGISTERED; s11b.session_id=11; s11b.inverter.serial="STORM"; s11b.timestamp_ms=3000;
  stale.register_session(11,"STORM"); stale.deliver(s11b); stale.drain();
  assert(sstate.live_sessions.count(11)==1);
  assert(sstate.latest_last_owner_session==11);
  stale.deliver(make_telemacy(11,"STORM",4000,1200)); stale.drain();
  assert(sstate.latest.last_telemetry_ms==4000);
  stale.registry.update_staleness(4000,300);
  assert(!sstate.stale);  // Fresh telemetry from the admitted session keeps it current.

  // Concurrency: two producer threads push metadata for two distinct live
  // sessions; coalescing keeps the queue bounded and the main loop drains all.
  Pipeline conc;
  FoxessEvent ca; ca.type=EventType::REGISTERED; ca.session_id=50; ca.inverter.serial="CA"; ca.timestamp_ms=1;
  FoxessEvent cb; cb.type=EventType::REGISTERED; cb.session_id=51; cb.inverter.serial="CB"; cb.timestamp_ms=1;
  conc.register_session(50,"CA"); conc.register_session(51,"CB");
  conc.deliver(ca); conc.deliver(cb); conc.drain();
  std::thread one([&]{ for(int i=0;i<1000;++i) { FoxessEvent e; e.type=EventType::METADATA; e.session_id=50; e.inverter.serial="CA"; e.timestamp_ms=1000+i; conc.queue.push(e); } });
  std::thread two([&]{ for(int i=0;i<1000;++i) { FoxessEvent e; e.type=EventType::METADATA; e.session_id=51; e.inverter.serial="CB"; e.timestamp_ms=1000+i; conc.queue.push(e); } });
  one.join(); two.join();  // Let producers finish, then drain everything.
  conc.drain();
  // Coalescing keeps one (latest) metadata per session; the final timestamp wins.
  assert(conc.registry.devices().at("CA").last_event_ms==1999);
  assert(conc.registry.devices().at("CB").last_event_ms==1999);

  // --- Regression: owner's DISCONNECTED event evicted during queue saturation ---
  // The owner (session 20) sends telemetry and then disconnects. During the
  // saturation burst, session 20's DISCONNECTED event is evicted from the queue
  // (by a later critical event), but the worker still calls
  // unregister_session(20) on the LiveSessionTable. The registry (via
  // reconcile) sees session 20 as dead, and the older surviving session (10)
  // reclaims ownership from its next fresh telemetry.
  Pipeline sat;
  FoxessEvent s10c; s10c.type=EventType::REGISTERED; s10c.session_id=10; s10c.inverter.serial="SAT"; s10c.timestamp_ms=5;
  FoxessEvent s20c; s20c.type=EventType::REGISTERED; s20c.session_id=20; s20c.inverter.serial="SAT"; s20c.timestamp_ms=6;
  sat.register_session(10,"SAT"); sat.register_session(20,"SAT");
  sat.deliver(s10c); sat.deliver(s20c);
  // Session 20 (owner) sends fresh telemetry.
  sat.deliver(make_telemacy(20,"SAT",100,2000));
  sat.drain();
  assert(sat.registry.devices().at("SAT").latest_last_owner_session==20);
  assert(sat.registry.devices().at("SAT").live_sessions.count(20)==1);
  // Saturate the queue with DISCONNECTED events for other sessions.
  for(uint32_t i=0;i<FoxessEventQueue::CAPACITY;++i) {
    FoxessEvent ev; ev.type=EventType::DISCONNECTED; ev.session_id=100+i;
    ev.inverter.serial="GHOST"; sat.deliver(ev);
  }
  // Session 20 disconnects: its DISCONNECTED event evicts session 100's
  // (the oldest) and succeeds; the queue is now full with critical events.
  FoxessEvent d20; d20.type=EventType::DISCONNECTED; d20.session_id=20; d20.inverter.serial="SAT"; d20.timestamp_ms=110;
  sat.deliver(d20);
  // The worker updates the authoritative table regardless of queue state.
  sat.unregister_session(20);
  // Drain the queue — DISCONNECTED events are harmless in apply().
  sat.drain();
  // Session 10 is still live in the table. Deliver fresh telemetry from it.
  sat.deliver(make_telemacy(10,"SAT",130,1500));
  sat.drain();  // reconcile sees session 20 dead; apply accepts session 10's data.
  const auto &sat_state = sat.registry.devices().at("SAT");
  assert(sat_state.latest_last_owner_session==10);
  assert(sat_state.live_sessions.count(20)==0);
  assert(sat_state.live_sessions.count(10)==1);
  assert(sat_state.latest.last_telemetry_ms==130);
  assert(sat_state.latest.telemetry.ac_power_w==1500);
  // The evicted DISCONNECTED event does not matter — the table knows session 20 is dead.
}
