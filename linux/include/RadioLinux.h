#pragma once
#include "MeshRadio.h"
namespace MeshRadio {
void selectLinuxAdapter(uint16_t index,bool test);
void stopLinuxRadio();
void injectLinuxTestFrame(const RxPacket& packet);
}
