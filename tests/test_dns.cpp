// Host unit test is run by tests/run_host_tests.sh.
#include <cassert>
#include <cstdint>
#include <string>
#include <vector>
#include <iostream>
#include "foxess_dns_packet.h"

using esphome::foxess_gateway::FoxessDnsPacket;
static std::vector<uint8_t> query(const std::string &name, uint16_t type) {
  std::vector<uint8_t> v{0x12,0x34,0x01,0x00,0x00,0x01,0,0,0,0,0,0};
  size_t off=0;
  while (off < name.size()) {
    size_t dot=name.find('.',off);
    if(dot==std::string::npos)dot=name.size();
    v.push_back(static_cast<uint8_t>(dot-off));
    for(size_t i=off;i<dot;++i)v.push_back(name[i]);
    off=dot+1;
  }
  v.push_back(0);v.push_back(static_cast<uint8_t>(type>>8));v.push_back(type&255);
  v.push_back(0);v.push_back(1);return v;
}
int main() {
  const std::vector<std::string> domains={"foxesscloud.com","*.foxesscloud.com"};
  const uint8_t ip[4]={8,209,116,72};
  uint8_t result[512]{};
  for (const std::string name : {"foxesscloud.com", "A.FOXESSCLOUD.COM", "a.b.foxesscloud.com"}) {
    auto q=query(name,1);
    size_t n=FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip);
    assert(n==q.size()+16);
    assert(result[2]==0x85 && result[3]==0x00); // QR AA RD, NOERROR
    assert(result[6]==0 && result[7]==1); // one answer
    for(int i=0;i<4;i++)assert(result[n-4+i]==ip[i]);
  }
  {
    auto q=query("elsewhere.example",1);
    FoxessDnsPacket::Question question;
    size_t n=FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip,&question);
    assert(n==q.size());assert((result[3]&15)==3); // NXDOMAIN
    assert(question.hostname == "elsewhere.example" && question.type == 1);
    assert(std::string(question.result) == "NXDOMAIN");
  }
  {
    auto q=query("A.FOXESSCLOUD.COM",28); // AAAA -> NODATA
    FoxessDnsPacket::Question question;
    size_t n=FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip,&question);
    assert(n==q.size());assert((result[3]&15)==0);assert(result[7]==0);
    assert(question.hostname == "a.foxesscloud.com" && question.type == 28);
    assert(std::string(question.result) == "NODATA");
  }
  {
    // dig defaults to EDNS(0) and adds an OPT record in the additional section.
    auto q=query("foxesscloud.com",1);
    q[11]=1;  // ARCOUNT = 1
    q.insert(q.end(), {0, 0,41, 0x04,0xD0, 0,0,0,0, 0,0});  // OPT, UDP=1232
    size_t n=FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip);
    assert(n==q.size()+16);
    assert(result[7]==1 && result[11]==1);  // A answer plus OPT
    for(int i=0;i<4;i++)assert(result[n-11-4+i]==ip[i]);
    assert(result[n-10]==0 && result[n-9]==41); // OPT type
  }
  {
    auto q=query("foxesscloud.com",28); // AAAA with EDNS -> NODATA plus OPT
    q[11]=1;
    q.insert(q.end(), {0, 0,41, 0x04,0xD0, 0,0,0,0, 0,0});
    size_t n=FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip);
    assert(n==q.size() && result[7]==0 && result[11]==1);
  }
  {
    auto q=query("foxesscloud.com",1); // malformed OPT RDLEN
    q[11]=1;
    q.insert(q.end(), {0, 0,41, 0x04,0xD0, 0,0,0,0, 0,4});
    assert(FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip)==0);
  }
  {
    auto q=query("foxesscloud.com",1);
    q[12]=0xc0; // unsupported compressed question
    assert(FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip)==0);
  }
  {
    auto q=query("foxesscloud.com",1);
    q[4]=0;q[5]=2; // unsupported multiple questions
    assert(FoxessDnsPacket::respond(q.data(),q.size(),result,sizeof(result),domains,ip)==0);
  }
  std::cout<<"DNS tests passed\n";
}
