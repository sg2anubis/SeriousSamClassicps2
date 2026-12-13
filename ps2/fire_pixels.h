#pragma once

#include <cstdlib>
#include <memory>

// The EE renderer runs on one thread. Each texture owns its slot until the
// pixel owner is destroyed, including across frame and sector boundaries.
namespace fire_pixels {
constexpr unsigned SlotBytes = 16 * 1024;
struct Slot {
  alignas(128) unsigned int data[SlotBytes / sizeof(unsigned int)];
};
inline Slot slots[4];
inline bool busy[4]{};

inline void Release(void* ptr) noexcept
{
  for (unsigned i = 0; i < 4; ++i) {
    if (ptr == slots[i].data) {
      busy[i] = false;
      return;
    }
  }
  // A later reset of the same owner may have installed ordinary heap data.
  std::free(ptr);
}

using Pixels = std::unique_ptr<unsigned int, decltype(&free)>;

template<class Allocate, class Reclaim>
Pixels Acquire(unsigned bytes, Allocate allocate, Reclaim reclaim)
{
  if (bytes && bytes <= SlotBytes) {
    for (unsigned i = 0; i < 4; ++i) {
      if (busy[i]) continue;
      busy[i] = true;
      return Pixels(slots[i].data, Release);
    }
  }
  Pixels pixels(nullptr, free);
  if (bytes) {
    do {
      pixels.reset(allocate(bytes));
    } while (!pixels && reclaim());
  }
  return pixels;
}
} // namespace fire_pixels
