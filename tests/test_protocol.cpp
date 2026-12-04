#include "foxess_protocol.h"
#include "fixtures/golden.h"
#include <cassert>
#include <vector>
#include <cstring>
using namespace esphome::foxess_gateway;
int main() {
  const auto &raw=golden::reg_48_0;
  for (size_t split=0;split<=sizeof(raw);++split) {
    FrameParser parser; unsigned count=0;
    auto cb=[&](FrameView f){ ++count; assert(f.size==sizeof(raw)); assert(std::memcmp(f.raw,raw,f.size)==0); };
    parser.feed(raw,split,cb); parser.feed(raw+split,sizeof(raw)-split,cb); assert(count==1);
  }
  FrameParser parser; unsigned count=0;
  auto cb=[&](FrameView){ ++count; };
  std::vector<uint8_t> stream={1,2,0x7e,0x7f,0,0x7e,0x7e,0,0,0,0,0,0xff,0xff};
  std::vector<uint8_t> bad(raw,raw+sizeof(raw)); bad[12]^=1;
  stream.insert(stream.end(),bad.begin(),bad.end());
  stream.insert(stream.end(),raw,raw+sizeof(raw)); stream.insert(stream.end(),raw,raw+sizeof(raw));
  parser.feed(stream.data(),stream.size(),cb); assert(count==2); assert(parser.crc_errors==1); assert(parser.malformed>0);
  uint8_t device[4]={1,2,3,4}; std::vector<uint8_t> payload(MAX_FRAME-13,0x55), out(MAX_FRAME);
  assert(make_frame(0x7f,device,3,payload.data(),payload.size(),out.data(),out.size())==MAX_FRAME);
  parser.feed(out.data(),out.size(),cb); assert(count==3);
  assert(!make_frame(0x7f,device,3,payload.data(),MAX_FRAME,out.data(),out.size()));
  // Bad end and random bytes must not poison the next complete frame.
  bad.assign(raw,raw+sizeof(raw)); bad.back()=0;
  parser.feed(bad.data(),bad.size(),cb); parser.feed(raw,sizeof(raw),cb); assert(count==4);
  // Finding 4: plausible false length followed by valid frames recovers on idle.
  FrameParser stalled; unsigned recovered=0;
  auto receive=[&](FrameView){ ++recovered; };
  const uint8_t false_header[]={0x7e,0x7e,0,0,0,0,0,0x0f,0xf3};
  stalled.feed(false_header,sizeof(false_header),receive,1);
  for(int i=0;i<10;++i) stalled.feed(raw,sizeof(raw),receive,2);
  stalled.expire(15001,receive); assert(recovered==0);
  stalled.expire(15002,receive); assert(recovered==10 && stalled.malformed==1);
  // A real maximum-size fragmented frame may contain whole nested frames.
  std::memcpy(payload.data()+100,raw,sizeof(raw));
  make_frame(0x7f,device,3,payload.data(),payload.size(),out.data(),out.size());
  FrameParser large; unsigned complete=0;
  for(size_t i=0;i<out.size();i+=64) {
    size_t n=std::min(size_t(64),out.size()-i);
    large.feed(out.data()+i,n,[&](FrameView f){ ++complete; assert(f.size==MAX_FRAME); },i*100);
  }
  assert(complete==1 && large.malformed==0);
  FrameParser abandoned;
  abandoned.feed(false_header,sizeof(false_header),receive,0);
  abandoned.expire(15000,receive);
  abandoned.feed(raw,sizeof(raw),receive,15001); assert(recovered==11);
  uint32_t rng=1234;
  for (int i=0;i<100000;++i) { rng=rng*1664525+1013904223; uint8_t byte=rng>>24; parser.feed(&byte,1,cb); }
}
