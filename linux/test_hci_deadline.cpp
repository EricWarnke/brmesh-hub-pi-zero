#include "HciDeadline.h"

using LinuxHci::remainingMs;
static_assert(remainingMs(100, 100) == 400);
static_assert(remainingMs(100, 499) == 1);
static_assert(remainingMs(100, 500) == 0);
static_assert(remainingMs(100, 501) == 0);  // No negative poll timeout.
static_assert(remainingMs(0xfffffffeu, 1) == 397);  // millis() rollover.
static_assert(remainingMs(0xfffffffeu, 398) == 0);

int main() {}
