#pragma once
// Classic BPF program for the raw HCI socket. Opt-in (--hci-filter): it
// checks two fixed offsets, while MeshRadio's parser walks every AD
// structure, so it stays off until verified on a real Zero W. The scan runs with duplicate
// filtering off, so every nearby BLE device (phones, TVs, beacons) produces
// a steady stream of advertising reports. Without this filter each report
// wakes the hub and is parsed in user space only to be thrown away.
//
// Packets as the socket sees them (packet type byte first):
//   [0]=0x04 event  [1]=event code  [2]=length  [3]=LE subevent
//   [4]=report count  [5]=event type  [6]=address type  [7..12]=address
//   [13]=data length  [14..]=advertising data
// BRMesh frames carry manufacturer data FF F0 FF, either as the first AD
// structure (type at [15]) or after the 3-byte flags structure (type at
// [18]). Everything that isn't a single legacy advertising report (command
// complete/status, multi-report events) is passed through unchanged, and
// MeshRadio's own parser still checks every packet that gets through.
#include <linux/filter.h>

namespace LinuxHci {
inline const sock_filter kAdvertFilter[]={
  BPF_STMT(BPF_LD|BPF_B|BPF_ABS,1),                  // event code
  BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,0x3e,0,10),         // not LE meta -> accept
  BPF_STMT(BPF_LD|BPF_B|BPF_ABS,3),                  // LE subevent
  BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,0x02,0,8),          // not adv report -> accept
  BPF_STMT(BPF_LD|BPF_B|BPF_ABS,4),                  // report count
  BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,1,0,6),             // several reports -> accept
  BPF_STMT(BPF_LD|BPF_W|BPF_ABS,15),                 // AD type + 3 bytes
  BPF_STMT(BPF_ALU|BPF_AND|BPF_K,0xffffff00),
  BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,0xfff0ff00,3,0),    // FF F0 FF first -> accept
  BPF_STMT(BPF_LD|BPF_W|BPF_ABS,18),                 // after flags
  BPF_STMT(BPF_ALU|BPF_AND|BPF_K,0xffffff00),
  // Falls through to accept on a match, else to drop. Short packets end
  // the program at the load above, which also drops them.
  BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,0xfff0ff00,0,1),
  BPF_STMT(BPF_RET|BPF_K,0xffff),                    // accept
  BPF_STMT(BPF_RET|BPF_K,0),                         // drop
};
inline sock_fprog advertFilter() {
  return {static_cast<unsigned short>(sizeof(kAdvertFilter)/sizeof(kAdvertFilter[0])),
          const_cast<sock_filter*>(kAdvertFilter)};
}
}
