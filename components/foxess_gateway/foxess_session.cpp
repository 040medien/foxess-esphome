#include "foxess_session.h"
#include "foxess_faults.h"
#include <algorithm>
#include <cstring>
#ifdef ESP_PLATFORM
#include "esphome/core/log.h"
#include <cstdio>
#endif
#include <vector>
#include <cctype>
namespace esphome::foxess_gateway {
namespace {
std::string relay_registration_serial(FrameView frame) {
  // FrameParser has already validated the frame delimiters and CRC.
  const auto *payload = frame.payload();
  // The function byte can vary between otherwise identical relay startups.
  if (frame.family() != 0x7e || frame.payload_size() != 28 ||
      std::memcmp(payload, "\x01\x00\x02\x02\x0f", 5) != 0)
    return {};
  const auto *serial = payload + 5;
  if (!std::all_of(serial, serial + 15, [](uint8_t c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
      }))
    return {};
  return std::string(reinterpret_cast<const char *>(serial), 15);
}

std::string ascii(const uint8_t *p,size_t n,bool printable_only=false) {
  std::string text;
  for (size_t i=0;i<n;++i) {
    if (!printable_only && p[i]>127) return {};
    if (!printable_only || (p[i]>=32 && p[i]<=126)) text+=char(p[i]);
  }
  auto first=text.find_first_not_of(" \t\r\n");
  if (first==std::string::npos) return {};
  return text.substr(first,text.find_last_not_of(" \t\r\n")-first+1);
}
}
void FoxessSession::emit(EventType type) { sink_({type,id_,now_,inverter_}); }
bool FoxessSession::on_data(const uint8_t *data,size_t length,uint64_t now_ms) {
  if (failed_ || disconnected_) return false;
  now_=now_ms;
  parser_.feed(data,length,[this](FrameView frame) {
    if (observer_) observer_(frame);
    if (!failed_) on_frame(frame);
  }, now_ms);
  return !failed_;
}
bool FoxessSession::on_idle(uint64_t now_ms) {
  return on_data(nullptr,0,now_ms);  // Expire stalled framing even with no TLS data.
}
void FoxessSession::disconnect(uint64_t now_ms) {
  if (disconnected_) return;
  disconnected_=true; now_=now_ms; emit(EventType::DISCONNECTED);
}
void FoxessSession::redecode() {
  if (!inverter_.has_telemetry) return;
  decode_telemetry(latest_payload_.data(),latest_payload_.size(),inverter_.model,inverter_.telemetry);
  bool active=inverter_.telemetry.fault_active;
  auto code=active ? fault_code_for(inverter_.telemetry) : std::string{};
  if (!code.empty() && (!previous_fault_ || code!=inverter_.last_fault_code)) {
    inverter_.last_fault_code=code; inverter_.last_fault_message=fault_message_for(code);
    inverter_.last_fault_ms=now_; emit(EventType::FAULT);
  } else if (!active && previous_fault_) emit(EventType::FAULT);
  previous_fault_=active;
}
void FoxessSession::on_frame(FrameView f) {
  auto p=f.payload(); size_t n=f.payload_size();
  if (!saw_initial_frame_) {
    saw_initial_frame_ = true;
    initial_function_ = f.function();
    initial_payload_size_ = n;
    std::copy_n(p, std::min(n, initial_payload_prefix_.size()), initial_payload_prefix_.begin());
  }
  if (!sender_ && inverter_.serial.empty()) {
    auto serial = relay_registration_serial(f);
    if (!serial.empty()) {
      inverter_.serial = std::move(serial);
      emit(EventType::REGISTERED);
      return;
    }
  }
  bool registration=f.family()==0x7e && n==28 && p[0]==1 && p[1]==0 && p[2]==1 && (p[3]==0x30 || p[3]==0x31);
  if (registration && step_==0 && (sender_ || inverter_.serial.empty())) {
    if (p[4]==0 || p[4]>n-5) return;
    auto serial=ascii(p+5,p[4]);
    if (serial.empty()) return;
    inverter_.serial=serial;
    if (!sender_) { emit(EventType::REGISTERED); return; }
  }
  int offset=-1; const uint8_t *ack=nullptr; size_t ack_size=0;
  static constexpr uint8_t FIRST[]={1,1,1,0,0}, THIRD[]={1};
  if (step_==0 && registration && !inverter_.serial.empty()) { offset=0x82; ack=FIRST; ack_size=5; }
  else if (step_==1 && f.family()==0x7e && f.size==17) offset=0x80;
  else if (step_==2 && f.family()==0x7e && f.size==14) { offset=0x81; ack=THIRD; ack_size=1; }
  if (sender_ && offset>=0) {
    uint32_t tail=((uint32_t(f.device()[1])<<16)|(uint32_t(f.device()[2])<<8)|f.device()[3])-0x71;
    uint8_t device[]={uint8_t(f.device()[0]|0x80),uint8_t(tail>>16),uint8_t(tail>>8),uint8_t(tail)};
    uint8_t out[18]; auto length=make_frame(0x7e,device,f.function()+offset,ack,ack_size,out,sizeof(out));
    if (!sender_(out,length)) { failed_=true; return; }
    if (++step_==1) emit(EventType::REGISTERED);  // ACK is independent of event delivery.
    if (step_==3) emit(EventType::READY);
    return;
  }
  if (f.family()==0x7e && std::memcmp(f.device(),"\x02\x00\x00\x00",4)==0 && f.function()==0 && n==238) {
    if (inverter_.serial.empty() && !missing_serial_logged_) {
      missing_serial_logged_ = true;
#ifdef ESP_PLATFORM
      char prefix[12]{};
      const size_t count = std::min<size_t>(initial_payload_size_, initial_payload_prefix_.size());
      size_t offset = 0;
      for (size_t i = 0; i < count; ++i)
        offset += std::snprintf(prefix + offset, sizeof(prefix) - offset, i ? " %02x" : "%02x",
                                static_cast<unsigned>(initial_payload_prefix_[i]));
      ESP_LOGW("foxess_session", "telemetry_missing_serial session=%u initial_func=0x%02x "
                                "initial_payload_len=%u initial_payload_prefix=%s",
               static_cast<unsigned>(id_), static_cast<unsigned>(initial_function_),
               static_cast<unsigned>(initial_payload_size_), prefix);
#endif
    }
    std::memcpy(latest_payload_.data(),p,n); inverter_.has_telemetry=true; inverter_.last_telemetry_ms=now_;
    redecode(); emit(EventType::TELEMETRY);
  } else if (f.family()==0x7e && f.function()==0 && std::memcmp(f.device(),"\x01\x00\x00\x00",4)==0 && n>=32) {
    std::vector<std::string> strings;
    for (size_t start=0;start<n;) {
      size_t end=start; while (end<n && p[end]) ++end;
      auto text=ascii(p+start,end-start,true);
      bool alnum=false; for (unsigned char c:text) alnum |= std::isalnum(c)!=0;
      if (!text.empty() && alnum) strings.push_back(text);
      start=end+1;
    }
    std::string model, family, firmware;
    for (const auto &s:strings) {
      if (model.empty() && s.find('-')!=std::string::npos) model=s;
      if (family.empty() && (s[0]=='M'||s[0]=='Q') && s.find('-')==std::string::npos && !(s.size()>=4 && s.substr(s.size()-4)=="V180")) family=s;
      if (firmware.empty() && std::isdigit(static_cast<unsigned char>(s[0])) && s.find('.')!=std::string::npos) firmware=s;
    }
    if (!model.empty()) inverter_.model=model;
    if (!family.empty()) inverter_.family=family;
    if (!firmware.empty()) inverter_.firmware=firmware;
    redecode(); emit(EventType::METADATA);
  } else if (f.family()==0x7e && f.function()==0 && std::memcmp(f.device(),"\x06\x00\x00\x00",4)==0 && n==38) {
    size_t end=0; while(end<n && p[end]) ++end;
    auto module=ascii(p,end,true);
    if (!module.empty()) inverter_.module=module;
    emit(EventType::METADATA);
  } else if (f.family()==0x7f && n>=4 && p[0]==1 && p[1]==5 && p[2]==1) {
    if (p[3]==1 && n>=12) { inverter_.mesh_role="root"; inverter_.mesh_peer_serial.clear(); }
    else if (p[3]==2 && n>=5 && p[4]>=1 && p[4]<=32 && n>=size_t(5+p[4])) {
      inverter_.mesh_role="follower"; inverter_.mesh_peer_serial=ascii(p+5,p[4]);
    } else return;
    emit(EventType::METADATA);
  }
}
}
