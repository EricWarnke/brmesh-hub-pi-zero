#pragma once
// Wakes the main loop from other threads (HTTP workers, the MQTT client)
// so it can sleep in poll() instead of polling on a fixed 10 ms tick.
namespace LinuxWake {
int fd();       // eventfd the main loop waits on; -1 if unavailable
void notify();  // thread-safe; safe to call before fd() is first used
void drain();   // main loop only
}
