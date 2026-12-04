#include <LinuxWake.h>
#include <cstdint>
#include <sys/eventfd.h>
#include <unistd.h>

namespace LinuxWake {
int fd() {
  static const int handle=eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC);
  return handle;
}
void notify() {
  const std::uint64_t one=1;
  if(fd()>=0) (void)!write(fd(),&one,sizeof(one));
}
void drain() {
  std::uint64_t count;
  if(fd()>=0) (void)!read(fd(),&count,sizeof(count));
}
}
