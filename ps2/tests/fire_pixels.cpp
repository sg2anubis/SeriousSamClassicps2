#include "../fire_pixels.h"
#include <cassert>
#include <cstdint>
#include <vector>

int main()
{
  using namespace fire_pixels;
  int attempts = 0, retries = 0;
  auto fail = [&](unsigned) -> unsigned* { ++attempts; return nullptr; };
  auto none = [] { return false; };
  std::vector<Pixels> held;
  for (unsigned i = 0; i < 4; ++i) {
    auto p = Acquire(16384, fail, none);
    assert(p && reinterpret_cast<uintptr_t>(p.get()) % 128 == 0);
    p.get()[4095] = i;
    held.push_back(std::move(p));
  }
  assert(!attempts);
  assert(!Acquire(16384, fail, none) && attempts == 1);
  auto* released = held[1].get();
  held[1].reset();
  assert(!Acquire(16385, fail, none));
  held[1] = Acquire(8192, fail, none);
  assert(held[1].get() == released);
  for (unsigned i : {0u,2u,3u}) assert(held[i].get()[4095] == i);
  auto p = Acquire(16384, [&](unsigned n) -> unsigned* {
    return retries == 2 ? static_cast<unsigned*>(std::malloc(n)) : nullptr;
  }, [&] { ++retries; return retries <= 2; });
  assert(p && retries == 2 && p.get_deleter() == free);
  held.clear();
  for (bool used : busy) assert(!used);
}
