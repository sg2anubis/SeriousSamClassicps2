#include <gsKit.h>
void TraceRoom(const char*, ...);
bool RoomDiagnosticsEnabled();
bool FlushTraceLog(const char* reason=nullptr);
#include <dmaKit.h>
#include <kernel.h>
#include <timer.h>
#include <unistd.h>
#include "graphics_guard.h"

// The release enables fast waits only for GIF. VIF1 is fenced separately.
// Resolve these before the individual gsKit archive members, including LTO
// calls within queue execution. Do not modify the SDK used by other projects.
static unsigned frame, words, seen, passes;
static long sector=-1;
static const char* phase="startup";
static unsigned reg(unsigned address) {
  return *reinterpret_cast<volatile unsigned*>(address);
}
static unsigned counter() {
  unsigned ticks;
  asm volatile("mfc0 %0,$9" : "=r"(ticks));
  return ticks;
}

void GuardFrame(unsigned rf, long id) {
  frame=rf;
  phase="world";
  words=0;
  if (sector!=id) {
    seen=0;
    sector=id;
    if (RoomDiagnosticsEnabled() && (id==21 || id==13 || id==9 || id==33)) {
      TraceRoom("SSPS2 GPU ENTER: frame=%u sector=%ld",frame,id);
      FlushTraceLog("gpu-enter");
    }
  }
}

void GuardStage(const char* name, unsigned bit, unsigned qwords) {
  phase=name;
  words=qwords;
  if (bit && !(seen & bit) && (sector==21 || sector==13 || sector==9 || sector==33)
      && RoomDiagnosticsEnabled()) {
    seen |= bit;
    TraceRoom("SSPS2 GPU MARK: frame=%u sector=%ld stage=%s qwc=%u",frame,sector,name,words);
  }
}
void GuardPresented() {
  if (sector==21 || sector==13 || sector==9 || sector==33) {
    if (RoomDiagnosticsEnabled() && !(seen & 1024)) {
      GuardStage("presented",1024);
      FlushTraceLog("gpu-pass");
    } else if (++passes%90==0 && RoomDiagnosticsEnabled()) {
      TraceRoom("SSPS2 GPU LIVE: frame=%u sector=%ld marks=%x",frame,sector,seen);
      FlushTraceLog("gpu-live");
    }
  }
  phase="between";
}

[[noreturn]] void GuardStop(const char* reason) {
  // Do not enqueue more work, reuse a live DMA source or call GS cleanup.
  TraceRoom("SSPS2 GPU STOP: reason=%s stage=%s frame=%u sector=%ld qwc=%u marks=%x",
            reason,phase,frame,sector,words,seen);
  TraceRoom("SSPS2 GPU REGS: csr=%08x gif=%08x vif1=%08x d1=%08x/%u d2=%08x/%u",
            unsigned(*GS_CSR),reg(0x10003020),reg(0x10003c00),
            reg(0x10009000),reg(0x10009020),reg(0x1000a000),reg(0x1000a020));
  FlushTraceLog();
  char browser[]="Browser";
  char* args[]={browser,nullptr};
  ExecOSD(1,args);
  for (;;) SleepThread();
}

// CP0 Count is wrap-safe over this interval. The poll ceiling also
// terminates a wait if the counter is stopped by a debugger.
template<class Ready>
static inline void waitFor(const char* what, Ready ready) {
  if (ready()) return;
  const unsigned start=counter();
  for (unsigned n=0;n<16000000;++n) {
    if (ready()) return;
    if (!(n&255) && counter()-start>=150000000u) break;
  }
  GuardStop(what);
}
extern "C" __attribute__((noinline)) void gsKit_finish() {
  waitFor("GS_FINISH",[]{ return (*GS_CSR & 2)!=0; });
}
extern "C" __attribute__((noinline)) void gsKit_vsync_wait() {
  *GS_CSR=*GS_CSR & 8;
  waitFor("VSYNC",[]{ return (*GS_CSR & 8)!=0; });
}
extern "C" __attribute__((noinline)) void dmaKit_wait_fast() {
  asm volatile("sync.l; sync.p" ::: "memory");
  waitFor("GIF_DMA",[]{ return !(reg(0x1000a000)&0x100); });
  asm volatile("sync.l" ::: "memory");
}

