#include <malloc.h>
#include <stdint.h>
#include "heap_trace.h"

void TraceRoom(const char*, ...);
extern void* ps2HeapOrigin;
namespace {
// Never print or allocate from an allocator hook. Keep the first eight
// failed requests per interval, with a separate total even on overflow.
struct Failure {
  const char* op;
  size_t bytes, alignment;
  void* caller;
  void* origin;
  unsigned frame;
  long sector;
};
unsigned gameFrame;
long gameSector;
struct Interval {
  Failure first[8];
  unsigned calls, frees, failures, frames, frameCalls, frameBytes, peakCalls, peakBytes;
  unsigned long long bytes;
} stats;
bool recording;
void* Record(void* p, size_t n, const char* op, void* pc, size_t alignment=0) {
  if (recording) {
    ++stats.frameCalls;
    stats.frameBytes+=n;
    if (!p && n) {
      if (stats.failures < 8)
        stats.first[stats.failures]={op,n,alignment,pc,ps2HeapOrigin,gameFrame,gameSector};
      ++stats.failures;
    }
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
void* __wrap_malloc(size_t n) { return Record(__real_malloc(n),n,"malloc",__builtin_return_address(0)); }
void* __wrap_realloc(void* p,size_t n) { return Record(__real_realloc(p,n),n,"realloc",__builtin_return_address(0)); }
void* __wrap_memalign(size_t a,size_t n) { return Record(__real_memalign(a,n),n,"memalign",__builtin_return_address(0),a); }
void* __wrap_calloc(size_t n,size_t sz) { return Record(__real_calloc(n,sz),n*sz,"calloc",__builtin_return_address(0)); }
void __wrap_free(void* p) {
  if (recording && p) ++stats.frees;
  __real_free(p);
}
// PS2SDK newlib _mallocr.c, 32-bit dlmalloc. No allocation probes or edits.
extern uintptr_t __malloc_av_[];
}
void HeapContext(unsigned frame,long sector) { gameFrame=frame; gameSector=sector; }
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
  if (report && (stats.frames || stats.failures)) {
    TraceRoom("SSPS2 ALLOC: frames=%u allocs=%u frees=%u bytes=%llu peak_frame_allocs=%u peak_frame_bytes=%u sector=%ld failed=%u",
      stats.frames,stats.calls,stats.frees,stats.bytes,stats.peakCalls,stats.peakBytes,sector,stats.failures);
    for (unsigned i=0; i<stats.failures && i<8; ++i) {
      const Failure& f=stats.first[i];
      TraceRoom("SSPS2 ALLOC FAIL: frame=%u sector=%ld op=%s bytes=%u align=%u ra=%08x origin=%08x",
                f.frame,f.sector,f.op,unsigned(f.bytes),unsigned(f.alignment),unsigned(uintptr_t(f.caller)),unsigned(uintptr_t(f.origin)));
    }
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
