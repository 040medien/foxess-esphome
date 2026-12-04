#include "foxess_session.h"
#include "foxess_event_queue.h"
#include "fixtures/golden.h"
#include <cassert>
#include <cstring>
#include <map>
#include <vector>
using namespace esphome::foxess_gateway;
void run(const uint8_t *const *requests,const size_t *sizes,const uint8_t *const *acks) {
  unsigned sent=0; std::vector<FoxessEvent> events;
  FoxessSession session(7,[&](const uint8_t *p,size_t n) {
    assert(sent<3); assert(n==(sent==0?18:sent==1?13:14));
    assert(std::memcmp(p,acks[sent++],n)==0); return true;
  },[&](const FoxessEvent &event){ events.push_back(event); });
  // Out-of-order short frames do not advance the handshake.
  assert(session.on_data(requests[2],sizes[2],0)); assert(session.step()==0);
  for (size_t i=0;i<3;++i) for (size_t j=0;j<sizes[i];++j) assert(session.on_data(requests[i]+j,1,10+i));
  assert(session.step()==3 && sent==3); assert(session.inverter().serial=="M1TEST123456");
  uint8_t out[512],device[]={2,0,0,0};
  size_t n=make_frame(0x7e,device,0,golden::payload_0,238,out,sizeof(out));
  session.on_data(out,n,100); assert(session.inverter().has_telemetry);
  // Metadata arriving later must re-decode earlier telemetry (Q1 PV count/fault rules).
  const char metadata[]="MODULE\0Q1\0Q1-2000-E\0\x31.22\0padding";
  device[0]=1; n=make_frame(0x7e,device,0,reinterpret_cast<const uint8_t *>(metadata),sizeof(metadata),out,sizeof(out));
  session.on_data(out,n,101); assert(session.inverter().model=="Q1-2000-E");
  assert(session.inverter().telemetry.pv_count==4 && !session.inverter().telemetry.fault_active);
  // Finding 2: partial and empty updates retain known fields and model rules.
  const auto known_family=session.inverter().family;
  uint8_t partial[32]={'N','E','W'};
  n=make_frame(0x7e,device,0,partial,sizeof(partial),out,sizeof(out)); session.on_data(out,n,101);
  assert(session.inverter().model=="Q1-2000-E" && session.inverter().family==known_family);
  assert(session.inverter().firmware=="1.22" && session.inverter().module.empty());
  assert(!session.inverter().telemetry.fault_active);
  std::memset(partial,0,sizeof(partial));
  n=make_frame(0x7e,device,0,partial,sizeof(partial),out,sizeof(out)); session.on_data(out,n,101);
  assert(session.inverter().model=="Q1-2000-E" && session.inverter().module.empty());
  const uint8_t mesh[]={1,5,1,2,4,'R','O','O','T'};
  n=make_frame(0x7f,device,0,mesh,sizeof(mesh),out,sizeof(out)); session.on_data(out,n,102);
  assert(session.inverter().mesh_peer_serial=="ROOT");
  const uint8_t root[]={1,5,1,1,0,6,1,2,3,4,5,6};
  n=make_frame(0x7f,device,0,root,sizeof(root),out,sizeof(out)); session.on_data(out,n,103);
  assert(session.inverter().mesh_role=="root" && session.inverter().mesh_peer_serial.empty());
  uint8_t module[38]={'M','1','0','3','0','0'}; device[0]=6;
  n=make_frame(0x7e,device,0,module,sizeof(module),out,sizeof(out)); session.on_data(out,n,104);
  assert(session.inverter().module=="M10300");
  // Model changes re-evaluate fault state; partial frames must not clear M1 faults.
  const char m1_info[40]="M1V184\0M1\0M1-800-E\0\x31.84\0";
  device[0]=1; n=make_frame(0x7e,device,0,reinterpret_cast<const uint8_t *>(m1_info),sizeof(m1_info),out,sizeof(out));
  session.on_data(out,n,105); assert(session.inverter().telemetry.fault_active);
  assert(session.inverter().firmware=="1.84" && session.inverter().module=="M10300");
  const auto fault=session.inverter().last_fault_code;
  n=make_frame(0x7e,device,0,partial,sizeof(partial),out,sizeof(out));
  session.on_data(out,n,106);
  assert(session.inverter().model=="M1-800-E" && session.inverter().telemetry.fault_active);
  assert(session.inverter().last_fault_code==fault);
  session.disconnect(200); auto count=events.size(); session.disconnect(201); assert(events.size()==count);
  assert(!session.on_data(out,n,202)); assert(events.back().type==EventType::DISCONNECTED);
}
int main() {
  const uint8_t *r0[]={golden::reg_48_0,golden::reg_48_1,golden::reg_48_2};
  const uint8_t *a0[]={golden::ack_48_0,golden::ack_48_1,golden::ack_48_2};
  const uint8_t *r1[]={golden::reg_49_0,golden::reg_49_1,golden::reg_49_2};
  const uint8_t *a1[]={golden::ack_49_0,golden::ack_49_1,golden::ack_49_2};
  size_t sizes[]={41,17,14}; run(r0,sizes,a0); run(r1,sizes,a1);
  // Observing a relay must preserve data events without running local bootstrap.
  std::vector<EventType> relay_events;
  FoxessSession relay(5, [](const uint8_t *, size_t) { assert(false); return false; },
                      [&](const FoxessEvent &event) { relay_events.push_back(event.type); });
  relay.set_relay_observer();
  assert(relay.on_data(r0[0], 5, 1));
  assert(relay.on_data(r0[0] + 5, sizes[0] - 5, 2));
  for (size_t i = 1; i < 3; ++i) assert(relay.on_data(r0[i], sizes[i], 3));
  assert(relay.on_data(r0[0], sizes[0], 4));
  uint8_t telemetry[512], telemetry_device[] = {2, 0, 0, 0};
  const auto frame_size = make_frame(0x7e, telemetry_device, 0, golden::payload_0, 238, telemetry, sizeof(telemetry));
  std::vector<uint8_t> mixed = {0, 0xff, 0x7f};
  mixed.insert(mixed.end(), telemetry, telemetry + frame_size);
  mixed[mixed.size() - 3] ^= 1;  // CRC-invalid frame before the good frame.
  mixed.insert(mixed.end(), telemetry, telemetry + frame_size);
  assert(relay.on_data(mixed.data(), mixed.size() - 10, 5));
  assert(relay.on_data(mixed.data() + mixed.size() - 10, 10, 6));
  assert(relay.inverter().serial == "M1TEST123456");
  assert(relay.inverter().has_telemetry && relay.parser().crc_errors == 1 && relay.step() == 0);
  assert((relay_events == std::vector<EventType>{EventType::REGISTERED, EventType::TELEMETRY}));

  // Finding 5: a saturated queue cannot delay any bootstrap ACK.
  FoxessEventQueue saturated;
  LiveSessionTable live_sessions;
  FoxessEvent notice; notice.type=EventType::DISCONNECTED;
  for(uint32_t i=0;i<FoxessEventQueue::CAPACITY;++i) { notice.session_id=100+i; saturated.push(notice); }
  unsigned ack_count=0;
  FoxessSession bootstrap(9,[&](const uint8_t *,size_t){ ++ack_count; return true; },[&](const FoxessEvent &e){
    assert(ack_count>0); saturated.push(e);
  });
  for(size_t i=0;i<3;++i) assert(bootstrap.on_data(r0[i],sizes[i],0));
  assert(bootstrap.step()==3 && ack_count==3);
  bootstrap.disconnect(1);
  // Liveness is tracked by LiveSessionTable, not the queue.
  assert(live_sessions.snapshot().empty());
  FoxessSession failed(1,[](const uint8_t *,size_t){ return false; },[](const FoxessEvent &){});
  assert(!failed.on_data(r0[0],41,0)); assert(failed.step()==0);
  FoxessSession malformed(2,[](const uint8_t *,size_t){ assert(false); return true; },[](const FoxessEvent &){});
  uint8_t payload[28]={1,0,1,0x31,255}, out[64], device[4]={1,0,0,0};
  auto n=make_frame(0x7e,device,0,payload,sizeof(payload),out,sizeof(out));
  assert(malformed.on_data(out,n,0)); assert(malformed.step()==0);
}
