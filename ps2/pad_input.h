#pragma once

enum PS2PadButton {
  PS2Cross, PS2Circle, PS2Square, PS2Triangle, PS2Start, PS2Select,
  PS2Up, PS2Down, PS2Left, PS2Right, PS2L1, PS2R1, PS2L2, PS2R2, PS2L3, PS2R3,
  PS2PadButtonCount
};

enum PS2PadAxis { PS2LeftX, PS2LeftY, PS2RightX, PS2RightY, PS2PadAxisCount };

struct PS2PadState {
  unsigned buttons = 0;
  float axes[PS2PadAxisCount]{};
  bool valid = false;

  bool Pressed(PS2PadButton button) const { return (buttons & (1u << button)) != 0; }
};

bool PS2PadPortOpen(int port);
PS2PadState PS2ReadPad(int port);
