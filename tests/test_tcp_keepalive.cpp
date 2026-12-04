#include "foxess_tcp_keepalive.h"
#include <cassert>
#include <unistd.h>
using namespace esphome::foxess_gateway;
int main() {
  int fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP); assert(fd>=0);
  assert(configure_tcp_keepalive([&](int level,int option,const int *value,size_t size) {
    return setsockopt(fd,level,option,value,size);
  }));
  int value=0; socklen_t size=sizeof(value);
  assert(getsockopt(fd,SOL_SOCKET,SO_KEEPALIVE,&value,&size)==0 && value!=0);
#ifdef __APPLE__
  constexpr int idle_option=TCP_KEEPALIVE;
#else
  constexpr int idle_option=TCP_KEEPIDLE;
#endif
  assert(getsockopt(fd,IPPROTO_TCP,idle_option,&value,&size)==0 && value==60);
  assert(getsockopt(fd,IPPROTO_TCP,TCP_KEEPINTVL,&value,&size)==0 && value==10);
  assert(getsockopt(fd,IPPROTO_TCP,TCP_KEEPCNT,&value,&size)==0 && value==3);
  close(fd);
  for (int fail=0;fail<4;++fail) {
    int calls=0;
    assert(!configure_tcp_keepalive([&](int,int,const int *,size_t) { return calls++==fail ? -1 : 0; }));
    assert(calls==fail+1);
  }
}
