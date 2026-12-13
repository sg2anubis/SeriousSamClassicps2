// Host regression test. Run from the checkout root using
// c++ -std=c++17 -O2 ps2/tests/quantize.cpp -o /tmp/quantize && /tmp/quantize
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>
#include <strings.h>
using u16 = std::uint16_t;
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using CTFileName = const char*;
#define stricmp strcasecmp
#define strnicmp strncasecmp
#include "../indexed_courtyard.h"

static bool converting;
void* operator new(std::size_t bytes)
{
  if (converting) std::abort();
  if (auto* p = std::malloc(bytes)) return p;
  throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main()
{
  static courtyard::QuantizeScratch scratch;
  static_assert(sizeof(scratch) == 128 * 1024);
  std::mt19937 rng(83);
  unsigned runs = 0;
  for (unsigned w = 1; w <= 128; w *= 2) {
    for (unsigned h = 1; h <= 128; h *= 2) {
      for (unsigned variant = 0; variant < 6; ++variant) {
        const unsigned n = w * h;
        for (unsigned i = 0; i < n; ++i) {
          scratch.input[i] = variant == 0 ? 0xffff : variant == 1 ? i :
              variant == 2 ? i % 257 : variant == 3 ? rng() % 14 : rng();
        }
        std::array<u8, 128 * 128 + 1> indices{};
        std::array<u32, 257> palette{};
        indices[n] = 73;
        palette[256] = 91;
        converting = true;
        courtyard::Quantize(scratch, n, indices.data(), palette.data());
        converting = false;
        if (indices[n] != 73 || palette[256] != 91) return 1;
        for (unsigned i = 0; i < n; ++i) {
          const auto rgba = palette[courtyard::ClutSlot(indices[i])];
          if (rgba >> 24 != 128) return 2;
          if (variant == 0 || variant == 3 || n <= 256) {
            const u16 color = scratch.input[i];
            const u32 expected = 0x80000000u | ((color & 31u) << 3)
                | (((color >> 5) & 31u) << 11) | (((color >> 10) & 31u) << 19);
            if (rgba != expected) return 3;
          }
        }
        ++runs;
      }
    }
  }
  std::printf("%u allocation-free palette conversions passed\n", runs);
}
