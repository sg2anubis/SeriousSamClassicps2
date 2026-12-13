#pragma once

// Pure time policy, independent of USB and the PS2 timer. Timestamps are
// elapsed session seconds. A prolonged slowdown only triggers once.
class SlowFrameGate {
  unsigned slow = 0;
  unsigned recovery = 0;
  bool armed = true;
  double nextAllowed = 0;
public:
  bool Sample(unsigned ms, double now) {
    if (ms < 150) {
      slow = 0;
      if (recovery < 10) ++recovery;
      if (recovery == 10) armed = true;
      return false;
    }
    recovery = 0;
    if (slow < 3) ++slow;
    if (!armed || now < nextAllowed || (ms < 350 && slow < 3)) return false;
    armed = false;
    nextAllowed = now + 30.0;
    return true;
  }
};
