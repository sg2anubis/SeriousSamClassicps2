#pragma once

#include <array>
#include <cstring>
#include <memory>
#include <vector>

namespace courtyard {

inline bool UsesPalette(const CTFileName& name)
{
  constexpr char prefix[] = "Textures/Levels/Hatshepsut/";
  const char* path = name;
  if (strnicmp(path, prefix, sizeof(prefix) - 1) != 0) return false;
  constexpr const char* names[] = {
    "BaseConcrete.tex", "Border03.tex", "Border04.tex", "Border06.tex",
    "Brick01.tex", "Brick02.tex", "Brick03.tex", "Brick04.tex", "Brick05.tex",
    "Floor1.tex", "Sealing03.tex", "Sealing04.tex", "Sealing05.tex",
    "Sealing07.tex", "Wall01.tex", "Wall03.tex"
  };
  return std::any_of(std::begin(names), std::end(names), [path](const char* file) {
    return stricmp(path + sizeof(prefix) - 1, file) == 0;
  });
}

inline unsigned Channel(unsigned color, unsigned channel)
{
  return (color >> (channel * 5)) & 31;
}

struct Box {
  unsigned begin, end, population, channel, range;
};

inline Box Measure(const std::vector<u16>& colors, const u16* counts, unsigned begin, unsigned end)
{
  Box box{begin, end, 0, 0, 0};
  std::array<unsigned, 3> lo{31, 31, 31}, hi{};
  for (unsigned i = begin; i < end; ++i) {
    const unsigned color = colors[i];
    box.population += counts[color];
    for (unsigned axis = 0; axis < 3; ++axis) {
      const unsigned value = Channel(color, axis);
      lo[axis] = std::min(lo[axis], value);
      hi[axis] = std::max(hi[axis], value);
    }
  }
  for (unsigned axis = 0; axis < 3; ++axis) {
    const unsigned range = hi[axis] - lo[axis];
    if (range > box.range) {
      box.range = range;
      box.channel = axis;
    }
  }
  return box;
}

// GS CSM1 swaps logical CLUT index bits 3 and 4.
constexpr unsigned ClutSlot(unsigned index)
{
  return (index & ~0x18u) | ((index & 8u) << 1) | ((index & 16u) >> 1);
}

inline void Quantize(const u16* input, unsigned count, u8* indices, u32* clut)
{
  constexpr unsigned colorCount = 1 << 15;
  auto frequencies = std::make_unique<u16[]>(colorCount);
  auto lookup = std::make_unique<u8[]>(colorCount);
  std::vector<u16> colors;
  colors.reserve(count);
  for (unsigned i = 0; i < count; ++i) {
    const u16 color = input[i] & (colorCount - 1);
    if (!frequencies[color]++) colors.push_back(color);
  }
  std::array<Box, 256> boxes{};
  boxes[0] = Measure(colors, frequencies.get(), 0, colors.size());
  unsigned paletteSize = 1;
  while (paletteSize < boxes.size()) {
    unsigned best = 0;
    unsigned score = 0;
    for (unsigned i = 0; i < paletteSize; ++i) {
      const unsigned candidate = boxes[i].range * boxes[i].population;
      if (candidate > score) {
        best = i;
        score = candidate;
      }
    }
    if (!score) break;
    const Box box = boxes[best];
    std::sort(colors.begin() + box.begin, colors.begin() + box.end, [&](u16 a, u16 b) {
      return Channel(a, box.channel) < Channel(b, box.channel);
    });
    unsigned mid = box.begin;
    unsigned countBefore = 0;
    do {
      countBefore += frequencies[colors[mid++]];
    } while (mid < box.end - 1 && countBefore < box.population / 2);
    boxes[best] = Measure(colors, frequencies.get(), box.begin, mid);
    boxes[paletteSize++] = Measure(colors, frequencies.get(), mid, box.end);
  }
  for (unsigned i = 0; i < paletteSize; ++i) {
    const Box& box = boxes[i];
    std::array<unsigned, 3> sum{};
    for (unsigned j = box.begin; j < box.end; ++j) {
      const unsigned color = colors[j];
      lookup[color] = i;
      for (unsigned axis = 0; axis < 3; ++axis) {
        sum[axis] += Channel(color, axis) * frequencies[color];
      }
    }
    const unsigned r = (sum[0] + box.population / 2) / box.population;
    const unsigned g = (sum[1] + box.population / 2) / box.population;
    const unsigned b = (sum[2] + box.population / 2) / box.population;
    clut[ClutSlot(i)] = 0x80000000u | (r << 3) | (g << 11) | (b << 19);
  }
  for (unsigned i = 0; i < count; ++i) indices[i] = lookup[input[i] & (colorCount - 1)];
}

} // namespace courtyard
