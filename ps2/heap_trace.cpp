#include <malloc.h>
#include <stdint.h>
#include "heap_trace.h"

void TraceRoom(const char*, ...);
namespace {
struct Interval {
  unsigned calls, frees, failures, frames, frameCalls, frameBytes, peakCalls, peakBytes;
  unsigned long long bytes;
} stats;
bool recording;
void* Record(void* p, size_t n) {
  if (recording) {
    ++stats.frameCalls;
    stats.frameBytes+=n;
    if (!p && n) ++stats.failures;
  }
  return p;
}
}
extern "C" {
void* __real_malloc(size_t);
void* __real_calloc(size_t,size_t);
void* __real_memalign(size_t,size_t);
void* __real_realloc(void*,size_t);
void __real_free(void*);
void* __wrap_malloc(size_t n) { return Record(__real_malloc(n),n); }
void* __wrap_realloc(void* p,size_t n) { return Record(__real_realloc(p,n),n); }
void* __wrap_memalign(size_t a,size_t n) { return Record(__real_memalign(a,n),n); }
void* __wrap_calloc(size_t n,size_t sz) { return Record(__real_calloc(n,sz),n*sz); }
void __wrap_free(void* p) {
  if (recording && p) ++stats.frees;
  __real_free(p);
}
// PS2SDK newlib _mallocr.c, 32-bit dlmalloc. No allocation probes or edits.
extern uintptr_t __malloc_av_[];
}
void HeapStart(bool enable) { stats={}; recording=enable; }
void HeapFrame() {
  if (!recording) return;
  ++stats.frames;
  stats.calls+=stats.frameCalls;
  stats.bytes+=stats.frameBytes;
  if (stats.frameCalls>stats.peakCalls) stats.peakCalls=stats.frameCalls;
  if (stats.frameBytes>stats.peakBytes) stats.peakBytes=stats.frameBytes;
  stats.frameCalls=stats.frameBytes=0;
}
void HeapSample(const char* event,long sector,bool report) {
  if (!recording) return;
  recording=false;
  if (report && stats.frames) {
    TraceRoom("SSPS2 ALLOC: frames=%u allocs=%u frees=%u bytes=%llu peak_frame_allocs=%u peak_frame_bytes=%u sector=%ld failed=%u",
      stats.frames,stats.calls,stats.frees,stats.bytes,stats.peakCalls,stats.peakBytes,sector,stats.failures);
    stats={};
  }
  const auto m=mallinfo();
  unsigned largest=m.keepcost, total=largest, count=0;
  bool valid=true;
  // Follow the same backward links as mallinfo. Reject mismatched layouts.
  static_assert(sizeof(uintptr_t)==4);
  for (unsigned i=1;valid && i<128;++i) {
    auto* head=__malloc_av_+2*i;
    for (uintptr_t p=head[3];p!=uintptr_t(head);) {
      if (p<0x100000 || p>0x1fffff0 || (p&7) || ++count>unsigned(m.ordblks)) {
        valid=false;
        break;
      }
      const auto* node=reinterpret_cast<const uintptr_t*>(p);
      unsigned bytes=node[1]&~3u;
      if (bytes<16 || bytes>0x2000000-p) { valid=false; break; }
      if (largest<bytes) largest=bytes;
      total+=bytes;
      p=node[3];
    }
  }
  valid=valid && total==unsigned(m.fordblks);
  int frag=valid && total ? int(100ull*(total-largest)/total) : -1;
  TraceRoom("SSPS2 HEAP SNAP: %s sector=%ld free=%u top=%u blocks=%u largest_chunk=%u frag_pct=%d",
    event,sector,unsigned(m.fordblks),unsigned(m.keepcost),unsigned(m.ordblks),valid?largest:0,frag);
  recording=true;
}
