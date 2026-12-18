// DRAFT - not part of the build. Counts EE heap calls per frame so the heap
// churn audit (ps2/drafts/AUDIT_001_89A.md) can be measured on hardware.
//
// Link with:  -Wl,--wrap=malloc,--wrap=free,--wrap=realloc,--wrap=calloc,--wrap=memalign
// --wrap redirects every undefined reference, including the ones inside
// libstdc++ (operator new) and the engine archives, to the __wrap_ versions.
//
// Call PS2AllocFrame() once per rendered frame (after EndFrame) and
// PS2AllocReport() from the 1-second STATS block. The log line is parsed by
// ps2/drafts/tools/analyze-ps2-log.py ("SSPS2 ALLOC:").
#include <cstddef>
#include <cstdio>

extern "C" {
void* __real_malloc(std::size_t);
void __real_free(void*);
void* __real_realloc(void*, std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_memalign(std::size_t, std::size_t);
}

void TraceRoom(const char* format, ...);

namespace {
// Plain counters: the EE is single-core and the IOP never calls into EE malloc.
// Interrupt handlers must not allocate, so no locking is needed here.
unsigned frameCalls, frameBytes, peakFrameCalls, peakFrameBytes;
unsigned intervalCalls, intervalFrees, intervalFrames;
unsigned long long intervalBytes;
bool counting = true;

inline void Count(std::size_t bytes) {
  if (!counting) return;
  ++frameCalls;
  frameBytes += static_cast<unsigned>(bytes);
}
}  // namespace

extern "C" {
void* __wrap_malloc(std::size_t bytes) { Count(bytes); return __real_malloc(bytes); }
void* __wrap_calloc(std::size_t n, std::size_t size) { Count(n * size); return __real_calloc(n, size); }
void* __wrap_realloc(void* p, std::size_t bytes) { Count(bytes); return __real_realloc(p, bytes); }
void* __wrap_memalign(std::size_t align, std::size_t bytes) { Count(bytes); return __real_memalign(align, bytes); }
void __wrap_free(void* p) {
  if (p && counting) ++intervalFrees;
  __real_free(p);
}
}

void PS2AllocFrame() {
  intervalCalls += frameCalls;
  intervalBytes += frameBytes;
  ++intervalFrames;
  if (frameCalls > peakFrameCalls) peakFrameCalls = frameCalls;
  if (frameBytes > peakFrameBytes) peakFrameBytes = frameBytes;
  frameCalls = frameBytes = 0;
}

void PS2AllocReport(long sector) {
  // TraceRoom formats into a static buffer; stop counting so the report is not
  // measured as part of the next frame if it ever allocates.
  counting = false;
  TraceRoom("SSPS2 ALLOC: frames=%u allocs=%u frees=%u bytes=%llu peak_frame_allocs=%u peak_frame_bytes=%u sector=%ld",
            intervalFrames, intervalCalls, intervalFrees, intervalBytes, peakFrameCalls, peakFrameBytes, sector);
  counting = true;
  intervalCalls = intervalFrees = intervalFrames = 0;
  intervalBytes = 0;
  peakFrameCalls = peakFrameBytes = 0;
}
