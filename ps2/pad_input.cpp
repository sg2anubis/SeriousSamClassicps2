#include <Engine/StdH.h>
#include <Engine/Base/Input.h>

#include <libpad.h>
#include <loadfile.h>

#include "pad_input.h"

namespace {

struct PadPort {
  alignas(64) unsigned char buffer[256]{};
  bool open = false;
  bool analogRequested = false;
};

PadPort ports[2];
bool initialized = false;

constexpr unsigned Masks[] = {
    PAD_CROSS, PAD_CIRCLE, PAD_SQUARE, PAD_TRIANGLE, PAD_START, PAD_SELECT,
    PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_L1, PAD_R1, PAD_L2, PAD_R2, PAD_L3, PAD_R3};
static_assert(sizeof(Masks) / sizeof(Masks[0]) == PS2PadButtonCount, "PS2 button mapping");

float Axis(unsigned raw)
{
  const int value = static_cast<int>(raw) - 128;
  if (abs(value) <= 20) return 0;
  return static_cast<float>(value - (value < 0 ? -20 : 20)) / 108.0f;
}

} // namespace

bool PS2PadPortOpen(int port)
{
  return port >= 0 && port < 2 && ports[port].open;
}

PS2PadState PS2ReadPad(int port)
{
  PS2PadState result;
  if (!PS2PadPortOpen(port)) return result;
  auto& pad = ports[port];
  const int state = padGetState(port, 0);
  if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) {
    if (state == PAD_STATE_DISCONN) pad.analogRequested = false;
    return result;
  }
  if (state == PAD_STATE_STABLE && !pad.analogRequested) {
    pad.analogRequested = padInfoMode(port, 0, PAD_MODECURID, 0) == PAD_TYPE_DUALSHOCK
                       || padSetMainMode(port, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK) == 1;
  }
  padButtonStatus data{};
  if (!padRead(port, 0, &data)) return result;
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
  if (SifLoadModule("rom0:SIO2MAN", 0, nullptr) < 0
      || SifLoadModule("rom0:PADMAN", 0, nullptr) < 0 || padInit(0) <= 0) return FALSE;
  initialized = true;
  for (int port = 0; port < 2; ++port) {
    ports[port].open = padPortOpen(port, 0, ports[port].buffer) == 1;
  }
  return ports[0].open;
}

CInput::~CInput()
{
  if (!initialized) return;
  for (int port = 0; port < 2; ++port) {
    if (ports[port].open) padPortClose(port, 0);
    ports[port].open = false;
    ports[port].analogRequested = false;
  }
  padEnd();
  initialized = false;
}

BOOL CInput::PlatformSetKeyNames() { return TRUE; }

LONG CInput::PlatformGetJoystickCount()
{
  return ports[1].open ? 2 : (ports[0].open ? 1 : 0);
}

BOOL CInput::CheckJoystick(INDEX joy)
{
  if (!PS2PadPortOpen(joy)) return FALSE;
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
  ClearInput();
  inp_bInputEnabled = TRUE;
}

void CInput::DisableInput()
{
  ClearInput();
  inp_bInputEnabled = FALSE;
}

void CInput::ClearRelativeMouseMotion() {}

void CInput::GetInput(BOOL bPreScan)
{
  if (!inp_bInputEnabled) return;
  for (INDEX joy = 0; joy < PlatformGetJoystickCount(); ++joy) {
    if (inp_abJoystickOn[joy]) ScanJoystick(joy, bPreScan);
  }
  inp_bLastPrescan = bPreScan;
}

BOOL CInput::ScanJoystick(INDEX joy, BOOL bPreScan)
{
  if (!PS2PadPortOpen(joy)) return FALSE;
  const auto state = PS2ReadPad(joy);
  const INDEX firstAxis = FIRST_JOYAXIS + joy * MAX_AXES_PER_JOYSTICK;
  for (INDEX i = 0; i < PS2PadAxisCount; ++i) {
    inp_caiAllAxisInfo[firstAxis + i].cai_fReading = state.axes[i];
  }
  if (!bPreScan) {
    const INDEX firstButton = FIRST_JOYBUTTON + joy * MAX_BUTTONS_PER_JOYSTICK;
    for (INDEX i = 0; i < PS2PadButtonCount; ++i) {
      inp_ubButtonsBuffer[firstButton + i] = state.Pressed(static_cast<PS2PadButton>(i)) ? 128 : 0;
    }
  }
  return TRUE;
}
