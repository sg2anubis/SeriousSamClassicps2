// Synthetic EE staging test. The wait callback models deferred DMA completion.
#include "ps2_arena.h"
#include <cassert>
#include <cstdio>

struct Transfer {
  const unsigned char* data;
  unsigned char tag;
  unsigned waits;
};

static void Wait(void* ctx, unsigned half) {
  auto& tx = static_cast<Transfer*>(ctx)[half];
  if (!tx.data) return;
  for (unsigned i = 0; i < 8192; ++i) assert(tx.data[i] == tx.tag);
  tx.data = nullptr;
  ++tx.waits;
}

int main() {
  alignas(128) static unsigned char storage[16384 + 64];
  Transfer pending[2]{};
  ps2::PingPongRing ring(storage + 64, 16384, Wait, pending);
  assert(ring.HalfBytes() == 8192);
  for (unsigned n = 0; n < 4096; ++n) {
    ring.Flip();
    unsigned half = ring.CurrentHalf();
    assert(!pending[half].data);
    auto* page = static_cast<unsigned char*>(ring.Allocate(8192));
    assert(page && page == storage + 64 + half * 8192);
    assert(!ring.Allocate(1));
    std::memset(page, n & 255, 8192);
    auto span = ring.Close();
    assert(span.data == page && span.qwords() == 512);
    pending[half].data = page;
    pending[half].tag = n & 255;
  }
  Wait(pending, 0);
  Wait(pending, 1);
  assert(pending[0].waits == 2048 && pending[1].waits == 2048);
  ring.Flip();
  auto* aligned = ring.Allocate(1, 128);
  bool alignment = aligned && reinterpret_cast<std::uintptr_t>(aligned) % 128 == 0;
  bool bounds = !ring.Allocate(static_cast<std::size_t>(-1));
  std::printf("4096 page checks passed, alignment=%d oversized-rejected=%d\n", alignment, bounds);
  return alignment && bounds ? 0 : 1;
}
