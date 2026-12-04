#pragma once
#include "MeshRadio.h"
namespace MeshRadio {
void selectLinuxAdapter(uint16_t index,bool test);
// Drop non-BRMesh advertising reports in the kernel. Off by default until
// verified on hardware; see HciFilter.h.
void setLinuxKernelFilter(bool enabled);
void stopLinuxRadio();
void injectLinuxTestFrame(const RxPacket& packet);
// For the main loop's poll(): the HCI socket (-1 when closed) and the
// milliseconds until the radio next needs loop(), or -1 for no deadline.
int linuxFd();
int linuxTimeoutMs();
}
