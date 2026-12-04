#pragma once
#ifdef ESP_PLATFORM
#include "lwip/sockets.h"
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#endif
namespace esphome::foxess_gateway {
// Detect silent peers without treating legitimate nighttime inactivity as failure.
constexpr int TCP_KEEPALIVE_IDLE_S = 60;
constexpr int TCP_KEEPALIVE_INTERVAL_S = 10;
constexpr int TCP_KEEPALIVE_PROBES = 3;
template<typename SetOption> bool configure_tcp_keepalive(SetOption set) {
  const int enabled=1, idle=TCP_KEEPALIVE_IDLE_S, interval=TCP_KEEPALIVE_INTERVAL_S, probes=TCP_KEEPALIVE_PROBES;
#ifdef __APPLE__
  constexpr int idle_option=TCP_KEEPALIVE;
#else
  constexpr int idle_option=TCP_KEEPIDLE;
#endif
  return set(SOL_SOCKET,SO_KEEPALIVE,&enabled,sizeof(enabled))==0 &&
         set(IPPROTO_TCP,idle_option,&idle,sizeof(idle))==0 &&
         set(IPPROTO_TCP,TCP_KEEPINTVL,&interval,sizeof(interval))==0 &&
         set(IPPROTO_TCP,TCP_KEEPCNT,&probes,sizeof(probes))==0;
}
}
