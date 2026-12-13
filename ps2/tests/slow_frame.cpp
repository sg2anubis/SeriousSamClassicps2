#include "../slow_frame.h"
#include <cassert>
int main() {
  SlowFrameGate gate;
  for (int i = 0; i < 1000; ++i) assert(!gate.Sample(80, i * 0.08));
  assert(!gate.Sample(349, 81));
  assert(!gate.Sample(149, 82));
  assert(!gate.Sample(150, 83));
  assert(!gate.Sample(150, 84));
  assert(gate.Sample(150, 85));
  for (int i = 0; i < 10; ++i) assert(!gate.Sample(50, 86 + i));
  assert(!gate.Sample(350, 114.99));
  assert(gate.Sample(350, 115));
  for (int i = 0; i < 500; ++i) assert(!gate.Sample(500, 116 + i));
  for (int i = 0; i < 9; ++i) assert(!gate.Sample(50, 620 + i));
  assert(!gate.Sample(500, 630));
  for (int i = 0; i < 10; ++i) assert(!gate.Sample(50, 631 + i));
  assert(gate.Sample(350, 641));
}
