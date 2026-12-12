#include <Engine/StdH.h>
#include <Engine/Base/Input.h>

#include <libpad.h>
#include <loadfile.h>

#include "pad_input.h"

INDEX inp_iMButton4Dn = 0x20040;
INDEX inp_iMButton4Up = 0x20000;
INDEX inp_iMButton5Dn = 0x10020;
INDEX inp_iMButton5Up = 0x10000;
INDEX inp_bMsgDebugger = FALSE;
INDEX inp_bForceJoystickPolling = TRUE;
INDEX inp_bAutoDisableJoysticks = FALSE;

namespace {

struct PadPort {
  alignas(64) unsigned char buffer[256]{};
  bool open = false;
  bool analogRequested = false;
  unsigned sampledButtons = 0;
  unsigned pendingPresses = 0;
};

PadPort ports[2];
bool attempted = false;
bool modulesLoaded = false;
bool initialized = false;

constexpr unsigned Masks[] = {
    PAD_CROSS, PAD_CIRCLE, PAD_SQUARE, PAD_TRIANGLE, PAD_START, PAD_SELECT,
    PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_L1, PAD_R1, PAD_L2, PAD_R2, PAD_L3, PAD_R3};
static_assert(sizeof(Masks) / sizeof(Masks[0]) == PS2PadButtonCount, "PS2 button mapping");

// Gameplay actions can keep a short press until the next authoritative scan.
constexpr unsigned GameplayButtons =
    (1u << PS2Cross) | (1u << PS2Circle) | (1u << PS2Square) | (1u << PS2Triangle) |
    (1u << PS2Select) | (1u << PS2L1) | (1u << PS2R1) | (1u << PS2L2) |
    (1u << PS2R2) | (1u << PS2L3);

float Axis(unsigned raw)
{
  const int value = static_cast<int>(raw) - 128;
  const float signedUnit = static_cast<float>(value) / (value < 0 ? 128.0f : 127.0f);
  const float magnitude = signedUnit < 0 ? -signedUnit : signedUnit;
  constexpr float Deadzone = 0.14f;
  if (magnitude <= Deadzone) return 0;
  const float travel = (magnitude - Deadzone) / (1.0f - Deadzone);
  const float shaped = travel * (0.35f + 0.65f * travel);
  return signedUnit < 0 ? -shaped : shaped;
}

void ClearPadPresses()
{
  for (auto& pad : ports) {
    pad.sampledButtons = 0;
    pad.pendingPresses = 0;
  }
}

void OpenPads()
{
  if (attempted) return;
  attempted = true;
  if (!modulesLoaded) {
    if (SifLoadModule("rom0:SIO2MAN", 0, nullptr) < 0
        || SifLoadModule("rom0:PADMAN", 0, nullptr) < 0) return;
    modulesLoaded = true;
  }
  if (padInit(0) <= 0) return;
  initialized = true;
  for (int port = 0; port < 2; ++port) {
    ports[port].open = padPortOpen(port, 0, ports[port].buffer) == 1;
  }
}

} // namespace

bool PS2PadPortOpen(int port)
{
  return port >= 0 && port < 2 && ports[port].open;
}

PS2PadState PS2ReadPad(int port)
{
  PS2PadState result;
  OpenPads();
  if (!PS2PadPortOpen(port)) return result;
  auto& pad = ports[port];
  const int state = padGetState(port, 0);
  if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) {
    if (state == PAD_STATE_DISCONN) {
      pad.analogRequested = false;
      pad.sampledButtons = 0;
      pad.pendingPresses = 0;
    }
    return result;
  }
  if (state == PAD_STATE_STABLE && !pad.analogRequested) {
    pad.analogRequested = padInfoMode(port, 0, PAD_MODECURID, 0) == PAD_TYPE_DUALSHOCK
                       || padSetMainMode(port, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK) == 1;
  }
  padButtonStatus data{};
  if (!padRead(port, 0, &data)) return result;
  result.valid = true;
  const unsigned pressed = ~data.btns;
  for (int i = 0; i < PS2PadButtonCount; ++i) {
    if (pressed & Masks[i]) result.buttons |= 1u << i;
  }
  if ((data.mode & 0xf0) == 0x70) {
    result.axes[PS2LeftX] = Axis(data.ljoy_h);
    result.axes[PS2LeftY] = Axis(data.ljoy_v);
    result.axes[PS2RightX] = Axis(data.rjoy_h);
    result.axes[PS2RightY] = Axis(data.rjoy_v);
  }
  return result;
}

BOOL CInput::PlatformInit()
{
  return TRUE;
}

CInput::~CInput()
{
  if (!initialized) return;
  for (int port = 0; port < 2; ++port) {
    if (ports[port].open) padPortClose(port, 0);
    ports[port].open = false;
    ports[port].analogRequested = false;
  }
  ClearPadPresses();
  padEnd();
  initialized = false;
  attempted = false;
}

BOOL CInput::PlatformSetKeyNames() { return TRUE; }

LONG CInput::PlatformGetJoystickCount()
{
  return 2;
}

BOOL CInput::CheckJoystick(INDEX joy)
{
  if (joy < 0 || joy >= PlatformGetJoystickCount()) return FALSE;
  inp_abJoystickHasPOV[joy] = FALSE;
  const INDEX first = FIRST_JOYAXIS + joy * MAX_AXES_PER_JOYSTICK;
  for (INDEX i = 0; i < PS2PadAxisCount; ++i) {
    auto& axis = inp_caiAllAxisInfo[first + i];
    axis.cai_bExisting = TRUE;
    axis.cai_slMin = -128;
    axis.cai_slMax = 127;
  }
  return TRUE;
}

void CInput::EnableInput(HWND)
{
  OpenPads();
  ClearInput();
  ClearPadPresses();
  inp_bInputEnabled = TRUE;
}

void CInput::DisableInput()
{
  ClearInput();
  ClearPadPresses();
  inp_bInputEnabled = FALSE;
}

void CInput::ClearRelativeMouseMotion() {}

void CInput::GetInput(BOOL bPreScan)
{
  if (!inp_bInputEnabled) return;
  if (inp_bPollJoysticks || inp_bForceJoystickPolling) {
    for (INDEX joy = 0; joy < PlatformGetJoystickCount(); ++joy) {
      if (inp_abJoystickOn[joy]) ScanJoystick(joy, bPreScan);
    }
  }
  inp_bLastPrescan = bPreScan;
}

BOOL CInput::ScanJoystick(INDEX joy, BOOL bPreScan)
{
  if (!PS2PadPortOpen(joy)) return FALSE;
  const auto state = PS2ReadPad(joy);
  auto& pad = ports[joy];
  if (state.valid) {
    pad.pendingPresses |= state.buttons & ~pad.sampledButtons & GameplayButtons;
    pad.sampledButtons = state.buttons;
  }
  const INDEX firstAxis = FIRST_JOYAXIS + joy * MAX_AXES_PER_JOYSTICK;
  for (INDEX i = 0; i < PS2PadAxisCount; ++i) {
    inp_caiAllAxisInfo[firstAxis + i].cai_fReading = state.axes[i];
  }
  if (!bPreScan) {
    const unsigned buttons = state.buttons | pad.pendingPresses;
    pad.pendingPresses = 0;
    const INDEX firstButton = FIRST_JOYBUTTON + joy * MAX_BUTTONS_PER_JOYSTICK;
    for (INDEX i = 0; i < PS2PadButtonCount; ++i) {
      inp_ubButtonsBuffer[firstButton + i] = (buttons & (1u << i)) ? 128 : 0;
    }
  }
  return TRUE;
}
