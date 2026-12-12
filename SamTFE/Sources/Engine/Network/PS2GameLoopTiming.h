#pragma once

#include <Engine/Base/Timer.h>

struct PS2GameLoopTiming {
  CTimerValue network{0LL}, receive{0LL}, stream{0LL}, prediction{0LL};
  CTimerValue actions{0LL}, timers{0LL}, movers{0LL}, world{0LL}, sync{0LL}, script{0LL};
  CTimerValue topEvent{0LL}, topMover{0LL};
  ULONG eventId = 0;
  ULONG moverId = 0;
};

// Points to the current GameMainLoop sample only while diagnostics are active.
extern PS2GameLoopTiming* ps2GameLoopTiming;

class PS2GamePhaseTimer {
public:
  explicit PS2GamePhaseTimer(CTimerValue PS2GameLoopTiming::*phase)
    : elapsed(ps2GameLoopTiming ? &(ps2GameLoopTiming->*phase) : nullptr)
  {
    if (elapsed) start = _pTimer->GetHighPrecisionTimer();
  }

  ~PS2GamePhaseTimer()
  {
    if (elapsed) *elapsed += _pTimer->GetHighPrecisionTimer() - start;
  }

private:
  CTimerValue* elapsed;
  CTimerValue start{};
};

class PS2EntityWorkTimer {
public:
  PS2EntityWorkTimer(ULONG id, CTimerValue PS2GameLoopTiming::*phase,
                     ULONG PS2GameLoopTiming::*entity)
    : sample(ps2GameLoopTiming), elapsed(phase), entityId(entity), id(id)
  {
    if (sample) start = _pTimer->GetHighPrecisionTimer();
  }

  ~PS2EntityWorkTimer()
  {
    if (!sample) return;
    const auto duration = _pTimer->GetHighPrecisionTimer() - start;
    if (duration > sample->*elapsed) {
      sample->*elapsed = duration;
      sample->*entityId = id;
    }
  }

private:
  PS2GameLoopTiming* sample;
  CTimerValue PS2GameLoopTiming::*elapsed;
  ULONG PS2GameLoopTiming::*entityId;
  ULONG id;
  CTimerValue start{};
};
