// DRAFT PC test for the rumble mixer:
//   g++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined ps2/drafts/modules/test_pad_rumble.cpp ps2/drafts/modules/pad_rumble.cpp
#include "pad_rumble.h"

#include <cassert>
#include <cstdio>

using namespace ps2rumble;

int main() {
  RumbleMixer mix;
  bool small;
  std::uint8_t large;

  mix.Sample(0, small, large);
  assert(!small && large == 0);

  // Double shotgun: both motors, large for 160 ms, small for 80 ms.
  mix.WeaponFired(DoubleShotgun, 1000);
  mix.Sample(1000, small, large);
  assert(small && large == 220);
  mix.Sample(1079, small, large);
  assert(small && large == 220);
  mix.Sample(1080, small, large);
  assert(!small && large == 220);
  mix.Sample(1160, small, large);
  assert(!small && large == 0);

  // Overlap: the strongest large value wins, the small motor ORs.
  mix.WeaponFired(Minigun, 2000);       // small 45 ms, large 70
  mix.Damaged(60.0f, 2010);             // full hit: large 255, small on
  mix.Sample(2020, small, large);
  assert(small && large == 255);
  mix.Sample(2500, small, large);
  assert(!small && large == 0);

  // Small damage is a tap on the large motor only.
  mix.Damaged(5.0f, 3000);
  mix.Sample(3001, small, large);
  assert(!small && large > 80 && large < 110);

  // Strength scales the large motor; disabling clears and silences.
  mix.Clear();
  mix.SetStrength(50);
  mix.WeaponFired(IronCannon, 4000);
  mix.Sample(4001, small, large);
  assert(large == 127);
  mix.SetEnabled(false);
  mix.Sample(4002, small, large);
  assert(!small && large == 0);
  mix.WeaponFired(IronCannon, 4003);
  mix.Sample(4004, small, large);
  assert(large == 0);
  mix.SetEnabled(true);
  mix.SetStrength(100);

  // Far explosions do nothing; near ones are strong.
  mix.Explosion(40.0f, 5000);
  mix.Sample(5001, small, large);
  assert(large == 0);
  mix.Explosion(2.0f, 5000);
  mix.Sample(5001, small, large);
  assert(small && large > 230);

  // More pulses than slots: no crash, still mixed.
  for (int i = 0; i < 20; ++i) mix.WeaponFired(Tommygun, 6000 + i);
  mix.Sample(6020, small, large);
  assert(small);

  // Timer wrap-around (about 49.7 days of milliseconds).
  mix.Clear();
  mix.WeaponFired(RocketLauncher, 0xFFFFFFF0u);
  mix.Sample(0x00000010u, small, large);
  assert(small && large == 170);
  mix.Sample(0x00000100u, small, large);
  assert(!small && large == 0);

  // Evict the short pulse even when the longer ones cross the timer wrap.
  mix.Clear();
  mix.Play({false, 255, 0, 5}, 0xfffffff0u);
  for (int i = 1; i <= RumbleMixer::Slots; ++i)
    mix.Play({false, 60, 0, 40}, 0xfffffff0u);
  mix.Sample(0xfffffff1u, small, large);
  assert(large == 60);

  // Unknown and commented-out weapon ids (pipebomb 10, flamer 12) are silent.
  assert(!WeaponPulse(0).small && WeaponPulse(99).large == 0 && WeaponPulse(12).large == 0);
  assert(WeaponPulse(14).small && WeaponPulse(16).large == 255);  // laser, iron cannon
  std::puts("pad_rumble: all checks passed");
  return 0;
}
