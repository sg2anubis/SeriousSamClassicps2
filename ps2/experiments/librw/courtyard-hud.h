#pragma once

#include <stdio.h>

class ReplayHud {
public:
  ReplayHud() : windowTicks(0), worstTicks(0), samples(0), fpsTenths(0) {}

  void Sample(unsigned elapsed)
  {
    if (elapsed > worstTicks) worstTicks = elapsed;
    windowTicks += elapsed;
    ++samples;
    if (samples == 30) {
      fpsTenths = static_cast<unsigned>(10.0 * ticksPerSecond * samples / windowTicks + 0.5);
      windowTicks = 0;
      samples = 0;
    }
  }

  void Format(char* text, const char* renderer) const
  {
    if (!fpsTenths) {
      sprintf(text, "%s  FPS --   WORST -- MS", renderer);
      return;
    }
    const unsigned msTenths = static_cast<unsigned>(10000.0 * worstTicks / ticksPerSecond + 0.5);
    sprintf(text, "%s  FPS %u.%u   WORST %u.%u MS", renderer,
             fpsTenths / 10, fpsTenths % 10, msTenths / 10, msTenths % 10);
  }

  template<class DrawRect>
  void Draw(const char* renderer, DrawRect& rect) const
  {
    char text[64];
    Format(text, renderer);
    int length = 0;
    while (text[length]) ++length;

    const int left = 32, top = 28, scale = 3, advance = 4 * scale;
    rect(left, top, left + 12 + length * advance, top + 25, false);
    for (int letter = 0; letter < length; ++letter) {
      const unsigned glyph = Glyph(text[letter]);
      for (int row = 0; row < 5; ++row) {
        const unsigned bits = (glyph >> (3 * (4 - row))) & 7;
        int column = 0;
        while (column < 3) {
          if (!(bits & (4 >> column))) {
            ++column;
            continue;
          }
          const int start = column++;
          while (column < 3 && (bits & (4 >> column))) ++column;
          const int x = left + 6 + letter * advance;
          const int y = top + 5 + row * scale;
          rect(x + start * scale, y, x + column * scale, y + scale, true);
        }
      }
    }
  }

private:
  // EE Count ticks at the processor clock. Each octal digit encodes a glyph row.
  static const unsigned ticksPerSecond = 294912000;
  static unsigned Glyph(char c)
  {
    switch (c) {
      case '0': return 075557;
      case '1': return 026227;
      case '2': return 071747;
      case '3': return 071717;
      case '4': return 055711;
      case '5': return 074717;
      case '6': return 074757;
      case '7': return 071111;
      case '8': return 075757;
      case '9': return 075717;
      case 'B': return 065656;
      case 'F': return 074644;
      case 'I': return 072227;
      case 'L': return 044447;
      case 'M': return 057555;
      case 'O': return 025552;
      case 'P': return 065644;
      case 'R': return 065655;
      case 'S': return 074717;
      case 'T': return 072222;
      case 'W': return 055575;
      case '.': return 000002;
      case '-': return 000700;
      default:  return 0;
    }
  }

  unsigned long long windowTicks;
  unsigned worstTicks, samples, fpsTenths;
};
