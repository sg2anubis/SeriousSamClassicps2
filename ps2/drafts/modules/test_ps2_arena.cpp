// DRAFT PC test for ps2_arena.h:
//   g++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined ps2/drafts/modules/test_ps2_arena.cpp && ./a.out
#include "ps2_arena.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

bool Aligned(const void* p, std::size_t a) { return reinterpret_cast<std::uintptr_t>(p) % a == 0; }

struct Vertex {
  float x, y, z, w;
};

void TestLinear() {
  alignas(64) static std::uint8_t memory[4096 + 13];
  ps2::LinearArena arena(memory + 13, 4096);  // misaligned on purpose
  void* a = arena.Allocate(10);
  void* b = arena.Allocate(10);
  assert(a && b && Aligned(a, 64) && Aligned(b, 64));
  assert(static_cast<std::uint8_t*>(b) - static_cast<std::uint8_t*>(a) == 64);
  void* q = arena.Allocate(3, 16);
  assert(Aligned(q, 16));
  const auto mark = arena.Mark();
  auto* verts = arena.NewArray<Vertex>(32);
  assert(verts && Aligned(verts, 16) && verts[31].w == 0.0f);
  arena.Rewind(mark);
  assert(arena.Used() == mark);
  assert(arena.Peak() >= mark + 32 * sizeof(Vertex));
  assert(!arena.Allocate(1 << 20));
  assert(arena.Failures() == 1);
  assert(!arena.Allocate(8, 3));  // non-power-of-two alignment is refused
  arena.Clear();
  assert(arena.Allocate(arena.Capacity(), 1));
  assert(arena.Free() == 0 && !arena.Allocate(1, 1));
}

void TestDoubleEnded() {
  alignas(64) static std::uint8_t memory[8192];
  ps2::DoubleEndedArena arena(memory, sizeof(memory));
  void* level = arena.AllocateFront(3000);
  void* room1 = arena.AllocateBack(1000);
  void* room2 = arena.AllocateBack(1000);
  assert(level && room1 && room2 && Aligned(room1, 64) && Aligned(room2, 64));
  assert(room2 < room1 && static_cast<std::uint8_t*>(room2) + 1000 <= room1);
  assert(!arena.AllocateBack(4096));  // would cross the front
  const unsigned failures = arena.Failures();
  assert(failures == 1);
  arena.ResetBack();
  assert(arena.BackUsed() == 0 && arena.FrontUsed() >= 3000);
  assert(arena.AllocateBack(4096));  // fits once the room data is gone
  assert(arena.Peak() >= 3000 + 4096);
  arena.ResetAll();
  assert(arena.Free() == arena.Capacity());
}

struct WaitLog {
  std::vector<unsigned> halves;
};

void RecordWait(void* user, unsigned half) { static_cast<WaitLog*>(user)->halves.push_back(half); }

void TestPingPong() {
  alignas(64) static std::uint8_t memory[16 * 1024];  // e.g. scratchpad: 2 x 8 KiB
  WaitLog log;
  ps2::PingPongRing ring(memory, sizeof(memory), RecordWait, &log, false);
  assert(ring.HalfBytes() == 8192);
  assert(!ring.Allocate(16));  // closed until the first Flip
  ring.Flip();
  void* first = ring.Allocate(20);  // rounds up to 2 qwords
  assert(first && Aligned(first, 16) && ring.Used() == 32);
  auto span = ring.Close();
  assert(span.data == first && span.qwords() == 2);
  ring.Flip();
  void* second = ring.Allocate(16);
  const auto distance = static_cast<std::uint8_t*>(second) - static_cast<std::uint8_t*>(first);
  assert(distance == 8192 || distance == -8192);  // the other half
  ring.Close();
  ring.Flip();
  assert(ring.Allocate(16) == first);  // back to the first half after its wait
  assert((log.halves == std::vector<unsigned>{1, 0, 1}));
  assert(!ring.Allocate(8192));
  assert(ring.Overflows() == 1);
}

}  // namespace

int main() {
  TestLinear();
  TestDoubleEnded();
  alignas(128) unsigned char storage[1088];
  ps2::DoubleEndedArena misaligned(storage + 64, 1024);
  assert(misaligned.AllocateFront(64, 128) == storage + 128);
  assert(misaligned.AllocateBack(64, 128) == storage + 1024);
  assert(!misaligned.AllocateBack(900, 128));
  TestPingPong();
  std::puts("ps2_arena: all checks passed");
  return 0;
}
