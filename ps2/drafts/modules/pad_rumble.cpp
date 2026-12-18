// DRAFT - not part of the build. See pad_rumble.h.
#include "pad_rumble.h"

#if defined(_EE)
#include <libpad.h>
#endif

namespace ps2rumble {

namespace {

inline bool After(std::uint32_t now, std::uint32_t until) {
  return static_cast<std::int32_t>(now - until) >= 0;  // wrap-safe
}

}  // namespace

Pulse WeaponPulse(int weapon) {
  switch (weapon) {
    case Knife:           return {false, 90, 0, 60};
    case Colt:            return {true, 0, 50, 0};
    case DoubleColt:      return {true, 0, 50, 0};
    case SingleShotgun:   return {true, 150, 60, 110};
    case DoubleShotgun:   return {true, 220, 80, 160};
    case Tommygun:        return {true, 0, 40, 0};
    case Minigun:         return {true, 70, 45, 45};
    case RocketLauncher:  return {true, 170, 70, 150};
    case GrenadeLauncher: return {true, 120, 60, 110};
    case Laser:           return {true, 0, 35, 0};
    case IronCannon:      return {true, 255, 120, 320};
    default:              return {};
  }
}

void RumbleMixer::Play(const Pulse& pulse, std::uint32_t nowMs) {
  if (!enabled || (!pulse.small && !pulse.large)) return;
  // Reuse a finished slot, or replace the one that ends first.
  Active* target = nullptr;
  for (auto& slot : active) {
    if (!slot.used || (After(nowMs, slot.smallUntil) && After(nowMs, slot.largeUntil))) {
      target = &slot;
      break;
    }
  }
  if (!target) {
    auto remaining = [nowMs](const Active& slot) {
      const auto small = slot.small && !After(nowMs, slot.smallUntil) ? slot.smallUntil - nowMs : 0u;
      const auto large = slot.large && !After(nowMs, slot.largeUntil) ? slot.largeUntil - nowMs : 0u;
      return small > large ? small : large;
    };
    target = &active[0];
    for (auto& slot : active)
      if (remaining(slot) < remaining(*target)) target = &slot;
  }
  target->used = true;
  target->small = pulse.small && pulse.smallMs;
  target->smallUntil = nowMs + pulse.smallMs;
  target->large = static_cast<std::uint8_t>(pulse.large * strength / 100u);
  target->largeUntil = nowMs + (target->large ? pulse.largeMs : 0);
}

void RumbleMixer::WeaponFired(int weapon, std::uint32_t nowMs) { Play(WeaponPulse(weapon), nowMs); }

void RumbleMixer::Damaged(float amount, std::uint32_t nowMs) {
  if (!(amount > 0)) return;
  // 5 HP is a tap, 50 HP or more is a full hit.
  float scale = amount / 50.0f;
  if (scale > 1.0f) scale = 1.0f;
  const auto large = static_cast<std::uint8_t>(80 + 175 * scale);
  const auto ms = static_cast<std::uint16_t>(120 + 280 * scale);
  Play({amount >= 20.0f, large, static_cast<std::uint16_t>(ms / 2), ms}, nowMs);
}

void RumbleMixer::Explosion(float distanceMeters, std::uint32_t nowMs) {
  if (!(distanceMeters >= 0 && distanceMeters <= 30.0f)) return;
  const float closeness = 1.0f - distanceMeters / 30.0f;
  const auto large = static_cast<std::uint8_t>(60 + 195 * closeness);
  Play({distanceMeters < 8.0f, large, 100, static_cast<std::uint16_t>(150 + 250 * closeness)}, nowMs);
}

void RumbleMixer::Clear() {
  for (auto& slot : active) slot = Active{};
}

void RumbleMixer::Sample(std::uint32_t nowMs, bool& smallOn, std::uint8_t& large) {
  smallOn = false;
  large = 0;
  if (!enabled) return;
  for (auto& slot : active) {
    if (!slot.used) continue;
    const bool smallLive = slot.small && !After(nowMs, slot.smallUntil);
    const bool largeLive = slot.large && !After(nowMs, slot.largeUntil);
    if (!smallLive && !largeLive) {
      slot.used = false;
      continue;
    }
    smallOn |= smallLive;
    if (largeLive && slot.large > large) large = slot.large;
  }
}

#if defined(_EE)

void PS2Rumble::Send(bool smallOn, std::uint8_t large) {
  // Byte 0 drives the small motor (0 or 1), byte 1 the large one (0-255),
  // matching the alignment set below. 0xff marks the unused slots.
  char direct[6] = {static_cast<char>(smallOn ? 1 : 0), static_cast<char>(large),
                    static_cast<char>(0xff), static_cast<char>(0xff),
                    static_cast<char>(0xff), static_cast<char>(0xff)};
  if (padSetActDirect(port, slot, direct) == 1) {
    lastSmall = smallOn;
    lastLarge = large;
  }
}

void PS2Rumble::Update(std::uint32_t nowMs) {
  const int padState = padGetState(port, slot);
  if (padState == PAD_STATE_DISCONN) {
    state = State::Waiting;  // re-align after a re-plug
    lastSmall = false;
    lastLarge = 0;
    mix.Clear();
    return;
  }
  if (padState != PAD_STATE_STABLE && padState != PAD_STATE_FINDCTP1) return;
  if (state == State::Waiting) {
    // The pad code asks for DualShock mode; actuators only appear after that.
    if (padInfoMode(port, slot, PAD_MODECURID, 0) != PAD_TYPE_DUALSHOCK) return;
    if (padInfoAct(port, slot, -1, 0) < 2) {
      state = State::Unsupported;
      return;
    }
    const char align[6] = {0, 1, static_cast<char>(0xff), static_cast<char>(0xff),
                           static_cast<char>(0xff), static_cast<char>(0xff)};
    if (padSetActAlign(port, slot, align) != 1) return;  // retry next frame
    state = State::Ready;
    lastSendMs = nowMs;
  }
  if (state != State::Ready) return;
  bool smallOn;
  std::uint8_t large;
  mix.Sample(nowMs, smallOn, large);
  // Only talk to the IOP when the motors change, plus a refresh every second
  // so a dropped request cannot leave a motor stuck on.
  if (smallOn != lastSmall || large != lastLarge || nowMs - lastSendMs >= 1000) {
    Send(smallOn, large);
    lastSendMs = nowMs;
  }
}

void PS2Rumble::StopNow() {
  mix.Clear();
  if (state == State::Ready && padGetState(port, slot) == PAD_STATE_STABLE) Send(false, 0);
}

#endif

}  // namespace ps2rumble
