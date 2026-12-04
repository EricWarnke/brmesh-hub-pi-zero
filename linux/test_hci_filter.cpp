// Runs the HCI advertising filter in the kernel on a Unix datagram socket
// pair, so it can be checked without a Bluetooth adapter.
#include "HciFilter.h"
#include <cstdint>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {
using Bytes=std::vector<std::uint8_t>;
Bytes advert(const Bytes& ad,std::uint8_t reports=1) {
  Bytes b{0x04,0x3e,0,0x02,reports,0x03,0x00,0x66,0x55,0x44,0x33,0x22,0x11,
          static_cast<std::uint8_t>(ad.size())};
  b.insert(b.end(),ad.begin(),ad.end());
  b.push_back(0xc9);  // RSSI
  b[2]=static_cast<std::uint8_t>(b.size()-3);
  return b;
}
Bytes fastcon(bool flags) {
  Bytes ad;
  if(flags) ad={0x02,0x01,0x02};
  ad.insert(ad.end(),{0x1b,0xff,0xf0,0xff});
  ad.resize(ad.size()+24,0x5a);
  return ad;
}
}

int main() {
  struct Case { const char* name; Bytes packet; bool pass; };
  const Case cases[]={
    {"command complete",{0x04,0x0e,0x04,0x01,0x0c,0x20,0x00},true},
    {"command status",{0x04,0x0f,0x04,0x00,0x01,0x06,0x20},true},
    {"other LE subevent",{0x04,0x3e,0x03,0x01,0x00,0x00},true},
    {"BRMesh after flags",advert(fastcon(true)),true},
    {"BRMesh without flags",advert(fastcon(false)),true},
    {"several reports",advert({0x02,0x01,0x06},2),true},
    {"phone advert",advert({0x02,0x01,0x1a,0x0a,0xff,0x4c,0x00,0x10,0x05,0x01,0x18,0x00,0x00,0x00}),false},
    {"other company FFF0-like",advert({0x02,0x01,0x06,0x05,0xff,0xf0,0xfe,0x00,0x00}),false},
    {"short advert",advert({0x02,0x01,0x06}),false},
  };
  int sv[2];
  if(socketpair(AF_UNIX,SOCK_DGRAM,0,sv)) { std::perror("socketpair"); return 1; }
  const sock_fprog program=LinuxHci::advertFilter();
  if(setsockopt(sv[1],SOL_SOCKET,SO_ATTACH_FILTER,&program,sizeof(program))) {
    std::perror("SO_ATTACH_FILTER"); return 1;
  }
  int failures=0;
  for(const auto& c:cases) {
    if(send(sv[0],c.packet.data(),c.packet.size(),0)!=static_cast<ssize_t>(c.packet.size())) {
      std::perror("send"); return 1;
    }
    std::uint8_t b[300];
    const bool got=recv(sv[1],b,sizeof(b),MSG_DONTWAIT)>0;
    std::printf("%-26s %s\n",c.name,got==c.pass?"ok":"FAIL");
    failures+=got!=c.pass;
  }
  close(sv[0]); close(sv[1]);
  return failures!=0;
}
