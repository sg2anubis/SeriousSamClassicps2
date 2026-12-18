// Run the wrapped entry points against stubs to isolate the interval counters.
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "alloc_counter.cpp"

static char report[256];
static int marker;
extern "C" {
void* __real_malloc(std::size_t) { return &marker; }
void* __real_calloc(std::size_t, std::size_t) { return &marker; }
void* __real_realloc(void*, std::size_t) { return &marker; }
void* __real_memalign(std::size_t, std::size_t) { return &marker; }
void __real_free(void*) {}
}
void TraceRoom(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(report, sizeof(report), fmt, args);
  va_end(args);
  __wrap_malloc(100); // diagnostic activity must be excluded
}
int main() {
  __wrap_malloc(4);
  __wrap_calloc(3, 4);
  __wrap_realloc(&marker, 16);
  __wrap_free(&marker);
  PS2AllocFrame();
  __wrap_memalign(64, 4096);
  PS2AllocFrame();
  PS2AllocReport(21);
  assert(!std::strcmp(report, "SSPS2 ALLOC: frames=2 allocs=4 frees=1 bytes=4128 peak_frame_allocs=3 peak_frame_bytes=4096 sector=21"));
  PS2AllocFrame();
  PS2AllocReport(13);
  assert(std::strstr(report, "frames=1 allocs=0 frees=0 bytes=0"));
  std::puts("alloc_counter: all checks passed");
}
