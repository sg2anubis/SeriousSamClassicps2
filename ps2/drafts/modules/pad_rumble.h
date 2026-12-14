// DRAFT - not part of the build. DualShock 2 rumble for the PS2 port.
//
// Two layers:
// - RumbleMixer: pure logic. Effects (weapon fire, damage, explosions) are timed
//   pulses on the small motor (on/off) and the large motor (0-255). The mixer
//   takes the strongest active value per motor. No libpad, so it runs in a PC test.
// - PS2Rumble: libpad glue for one port. It waits for a stable DualShock, checks
//   padInfoAct, calls padSetActAlign once, then padSetActDirect only when the
//   motor values change (each call is a SIF transfer to the IOP pad module).
//
// Wiring (once adopted), next to the existing pad code in ps2/pad_input.cpp:
//   static PS2Rumble rumble(0);                  // port 0, slot 0 (as PS2PadPortOpen)
//   PS2ReadPad(0); rumble.Update(nowMs);         // once per rendered frame
//   rumble.mixer().WeaponFired(WEAPON_MINIGUN);  // from the player weapon fire event
//   rumble.mixer().Damaged(amount);              // from CPlayer::ReceiveDamage
//   rumble.StopNow();                            // pause menu, Start-exit, before padPortClose
//
// A disconnected pad, a digital pad or rumble disabled in options all fall back
// to doing nothing. StopNow() before padPortClose() matters: the motors keep
// their last value into the PS2 browser otherwise.
#pragma once

#include <cstdint>

namespace ps2rumble {

// Matches enum WeaponType in SamTFE/Sources/Entities/PlayerWeapons.es (TFE):
// 10-13 and 15 are commented out there (pipebomb, flamer, ghostbuster).
enum Weapon : int {
  Knife = 1, Colt = 2, DoubleColt = 3, SingleShotgun = 4, DoubleShotgun = 5, Tommygun = 6,
  Minigun = 7, RocketLauncher = 8, GrenadeLauncher = 9, Laser = 14, IronCannon = 16
};

struct Pulse {
  bool small = false;          // small motor is on/off only
  std::uint8_t large = 0;      // 0-255
  std::uint16_t smallMs = 0;
  std::uint16_t largeMs = 0;
};

class RumbleMixer {
public:
  static constexpr int Slots = 8;

  void SetEnabled(bool on) { enabled = on; if (!on) Clear(); }
  bool Enabled() const { return enabled; }
  // 0-100%, applied to the large motor (the small motor stays on/off).
  void SetStrength(unsigned percent) { strength = percent > 100 ? 100 : percent; }

  void Play(const Pulse& pulse, std::uint32_t nowMs);
  void WeaponFired(int weapon, std::uint32_t nowMs);
  void Damaged(float amount, std::uint32_t nowMs);          // health points lost
  void Explosion(float distanceMeters, std::uint32_t nowMs); // nearby blast
  void Clear();

  // Motor values for this moment; expires finished pulses.
  void Sample(std::uint32_t nowMs, bool& smallOn, std::uint8_t& large);

private:
  struct Active {
    std::uint32_t smallUntil = 0, largeUntil = 0;
    std::uint8_t large = 0;
    bool small = false, used = false;
  };
  Active active[Slots];
  bool enabled = true;
  unsigned strength = 100;
};

// The weapon table: tuned by feel, short so automatic weapons don't blur together.
Pulse WeaponPulse(int weapon);

#if defined(_EE)
class PS2Rumble {
public:
  explicit PS2Rumble(int port, int slot = 0) : port(port), slot(slot) {}

  RumbleMixer& mixer() { return mix; }
  void Update(std::uint32_t nowMs);  // call once per frame after PS2ReadPad()
  void StopNow();                    // zero both motors immediately
  bool Active() const { return state == State::Ready; }

private:
  enum class State { Waiting, Ready, Unsupported };
  void Send(bool smallOn, std::uint8_t large);

  RumbleMixer mix;
  int port, slot;
  State state = State::Waiting;
  bool lastSmall = false;
  std::uint8_t lastLarge = 0;
  std::uint32_t lastSendMs = 0;
};
#endif

}  // namespace ps2rumble
