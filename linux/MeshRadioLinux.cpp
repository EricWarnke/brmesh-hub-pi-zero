// Linux/BlueZ kernel HCI transport for the upstream MeshRadio interface.
// This does not take the controller away from bluetoothd, and does not need
// it either: the hub powers the adapter up itself. Run no other
// scanner/advertiser on this adapter while the hub is active.
#include "MeshRadio.h"
#include "RadioLinux.h"
#include "HciDeadline.h"
#include "HciFilter.h"
#include <array>
#include <cerrno>
#include <deque>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace MeshRadio {
namespace {
constexpr int HCI_PROTOCOL=1, HCI_SOL=0, HCI_FILTER_OPT=2;
constexpr uint16_t LE_ADV_PARAMS=0x2006, LE_ADV_DATA=0x2008, LE_ADV_ENABLE=0x200a;
constexpr uint16_t LE_SCAN_PARAMS=0x200b, LE_SCAN_ENABLE=0x200c;
constexpr size_t MAX_QUEUE=48;
constexpr unsigned long HCI_DEV_UP=_IOW('H',201,int);
struct HciAddr { sa_family_t family; uint16_t index, channel; };
struct HciFilter { uint32_t types, events[2]; uint16_t opcode; };
int fd=-1;
uint16_t adapter=0;
bool scanning=false, advertising=false, simulation=false, kernelFilter=true;
uint32_t deadline=0, retry=0, received=0, sent=0, dropped=0;
std::deque<RxPacket> frames;

void report(const uint8_t* b,size_t n) {
  if(n<5 || b[0]!=4 || b[1]!=0x3e || b[3]!=2) return;
  n=std::min(n,static_cast<size_t>(b[2])+3);
  for(size_t p=5,i=0;i<b[4] && p+10<=n;++i) {
    const size_t end=p+9+b[p+8]; if(end>=n) break;
    for(size_t off=p+9;off<end && b[off];) {
      const size_t length=b[off];
      const size_t next=off+1+length;
      if(next>end) break;
      if(length>=4 && b[off+1]==0xff && b[off+2]==0xf0 && b[off+3]==0xff) {
        RxPacket item{};
        for(size_t j=0;j<6;++j) item.mac[j]=b[p+7-j];
        item.rssi=static_cast<int8_t>(b[end]);
        item.len=std::min(length-3,sizeof(item.data));
        memcpy(item.data,b+off+4,item.len);
        ++received;
        if(frames.size()<MAX_QUEUE) frames.push_back(item);
        else ++dropped;
      }
      off=next;
    }
    p=end+1;
  }
}
bool cmd(uint16_t op,const std::vector<uint8_t>& payload) {
  if(simulation) return true;
  std::vector<uint8_t> out{1,static_cast<uint8_t>(op),static_cast<uint8_t>(op>>8),static_cast<uint8_t>(payload.size())};
  out.insert(out.end(),payload.begin(),payload.end());
  if(send(fd,out.data(),out.size(),0)!=static_cast<ssize_t>(out.size())) {
    std::fprintf(stderr,"Bluetooth hci%u: %s%s\n",adapter,strerror(errno),
                 errno==ENETDOWN?" (check Bluetooth power and rfkill)":""); return false;
  }
  const uint32_t start=millis();
  for(;;) {
    // A negative timeout means wait forever to poll(), not "expired".
    const int remaining=LinuxHci::remainingMs(start,millis());
    if(!remaining) break;
    pollfd p{fd,POLLIN,0};
    const int ready=poll(&p,1,remaining);
    if(ready<0 && errno==EINTR) continue;
    if(ready<=0) break;
    uint8_t b[260]{};
    const ssize_t n=recv(fd,b,sizeof(b),MSG_DONTWAIT);
    if(n<=0) break;
    report(b,n);
    int error=-1;
    if(n>=7 && b[0]==4 && b[1]==14 && b[4]==(op&255) && b[5]==(op>>8)) error=b[6];
    if(n>=7 && b[0]==4 && b[1]==15 && b[5]==(op&255) && b[6]==(op>>8)) error=b[3];
    if(error==0) return true;
    if(error>=0) {
      std::fprintf(stderr,"Bluetooth hci%u command 0x%04x returned 0x%02x\n",adapter,op,error);
      return false;
    }
  }
  std::fprintf(stderr,"Bluetooth hci%u command 0x%04x timed out\n",adapter,op);
  return false;
}
void shutDown() {
  if(fd>=0) {
    if(advertising) cmd(LE_ADV_ENABLE,{0});
    if(scanning) cmd(LE_SCAN_ENABLE,{0,0});
    close(fd);
  }
  fd=-1; scanning=false; advertising=false; retry=millis()+3000;
}
}
void selectLinuxAdapter(uint16_t index,bool test) { adapter=index; simulation=test; }
void setLinuxKernelFilter(bool enabled) { kernelFilter=enabled; }
void stopLinuxRadio() { shutDown(); }
int linuxFd() { return fd; }
int linuxTimeoutMs() {
  if(simulation) return 10;  // test frames are injected from the main loop
  if(fd<0) return std::max<int32_t>(0,static_cast<int32_t>(retry-millis()));
  if(!advertising) return -1;
  return std::max<int32_t>(0,static_cast<int32_t>(deadline-millis()));
}

bool begin() {
  if(simulation) return true;
  fd=socket(AF_BLUETOOTH,SOCK_RAW|SOCK_CLOEXEC|SOCK_NONBLOCK,HCI_PROTOCOL);
  if(fd<0) {
    std::fprintf(stderr,"Bluetooth socket: %s\n",strerror(errno));
    shutDown(); return false;
  }
  // Power the adapter up if nothing else has (for example with bluetoothd
  // disabled). EALREADY means it was already up.
  if(ioctl(fd,HCI_DEV_UP,static_cast<int>(adapter)) && errno!=EALREADY)
    std::fprintf(stderr,"Bluetooth hci%u power-up: %s\n",adapter,strerror(errno));
  const HciAddr address{AF_BLUETOOTH,adapter,0};
  const HciFilter filter{1u<<4,{(1u<<14)|(1u<<15),1u<<(62-32)},0};
  if(bind(fd,reinterpret_cast<const sockaddr*>(&address),sizeof(address)) ||
     setsockopt(fd,HCI_SOL,HCI_FILTER_OPT,&filter,sizeof(filter))) {
    std::fprintf(stderr,"Bluetooth hci%u: %s\n",adapter,strerror(errno));
    shutDown(); return false;
  }
  if(kernelFilter) {
    const sock_fprog program=LinuxHci::advertFilter();
    if(setsockopt(fd,SOL_SOCKET,SO_ATTACH_FILTER,&program,sizeof(program)))
      std::fprintf(stderr,"Bluetooth hci%u: kernel filter not attached (%s)\n",adapter,strerror(errno));
  }
  // Passive, no per-address duplicate suppression (BRMesh lights share an address).
  scanning=cmd(LE_SCAN_PARAMS,{0,0x60,0,0x30,0,0,0}) && cmd(LE_SCAN_ENABLE,{1,0});
  if(!scanning) shutDown();
  return scanning;
}
void loop() {
  if(!simulation && fd<0) {
    if(static_cast<int32_t>(millis()-retry)>=0) begin();
    return;
  }
  if(advertising && static_cast<int32_t>(millis()-deadline)>=0) {
    if(!cmd(LE_ADV_ENABLE,{0})) { shutDown(); return; }
    advertising=false;
  }
  if(simulation) return;
  for(int i=0;i<64;++i) {
    uint8_t b[260];
    const ssize_t n=recv(fd,b,sizeof(b),MSG_DONTWAIT);
    if(n<0 && errno!=EAGAIN && errno!=EWOULDBLOCK && errno!=EINTR) shutDown();
    if(n<=0) break;
    report(b,n);
  }
}
bool ready() { return simulation || scanning; }
bool busy() { return advertising; }
bool broadcast(const fastcon::Frame& f,uint32_t duration) {
  if(!ready() || f.len!=fastcon::kFrameLen) return false;
  if(advertising && !cmd(LE_ADV_ENABLE,{0})) { shutDown(); return false; }
  advertising=false;
  std::vector<uint8_t> ad{31,2,1,2,27,0xff,0xf0,0xff};
  ad.insert(ad.end(),f.data,f.data+f.len);
  // Legacy nonconnectable advertising on the original Zero W controller.
  if(!(cmd(LE_ADV_PARAMS,{0xa0,0,0xb0,0,3,0,0,0,0,0,0,0,0,7,0}) &&
       cmd(LE_ADV_DATA,ad) && cmd(LE_ADV_ENABLE,{1}))) { shutDown(); return false; }
  advertising=true; deadline=millis()+duration; ++sent;
  return true;
}
void injectLinuxTestFrame(const RxPacket& p) {
  if(simulation && frames.size()<MAX_QUEUE) { frames.push_back(p); ++received; }
}
bool receive(RxPacket& out) {
  if(frames.empty()) return false;
  out=frames.front(); frames.pop_front(); return true;
}
uint32_t rxCount() { return received; }
uint32_t txCount() { return sent; }
uint32_t rxDropped() { return dropped; }
} // namespace MeshRadio
