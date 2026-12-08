#include <Engine/StdH.h>
#include <Engine/Base/Dreamcast/DCEvents.h>

#include "pad_input.h"

namespace {

struct MenuBinding {
  int key;
  unsigned mask;
};

constexpr unsigned Button(PS2PadButton button) { return 1u << button; }
constexpr MenuBinding Bindings[] = {
    {VK_UP, Button(PS2Up)}, {VK_DOWN, Button(PS2Down)},
    {VK_LEFT, Button(PS2Left)}, {VK_RIGHT, Button(PS2Right)},
    {VK_RETURN, Button(PS2Cross)}, {VK_ESCAPE, Button(PS2Circle) | Button(PS2Start)},
    {VK_BACK, Button(PS2Square)}, {VK_DELETE, Button(PS2Triangle)}};

MSG pending[sizeof(Bindings) / sizeof(Bindings[0])];
unsigned next = 0;
unsigned count = 0;
unsigned held = 0;
bool sentIdle = false;

} // namespace

BOOL PeekMessage(MSG* message, void*, UINT, UINT, UINT)
{
  if (next == count) {
    const unsigned buttons = PS2ReadPad(0).buttons;
    next = count = 0;
    for (const auto& binding : Bindings) {
      const bool down = (buttons & binding.mask) != 0;
      if (down != ((held & binding.mask) != 0)) {
        pending[count++] = {static_cast<UINT>(down ? WM_KEYDOWN : WM_KEYUP),
                            static_cast<WPARAM>(binding.key), 0, 0};
      }
    }
    held = buttons;
  }
  if (next < count) {
    *message = pending[next++];
    return TRUE;
  }
  // The front end updates its menu when it handles a message, even at rest.
  sentIdle = !sentIdle;
  if (!sentIdle) return FALSE;
  *message = {};
  return TRUE;
}

void TranslateMessage(MSG*) {}
void DispatchMessage(MSG*) {}

SHORT GetKeyState(int key)
{
  for (const auto& binding : Bindings) {
    if (binding.key == key) return (held & binding.mask) ? static_cast<SHORT>(0x8000) : 0;
  }
  return 0;
}

SHORT GetAsyncKeyState(int key) { return GetKeyState(key); }
BOOL IsIconic(void*) { return FALSE; }
BOOL GetCursorPos(LPPOINT point)
{
  if (!point) return FALSE;
  *point = {};
  return TRUE;
}
BOOL ScreenToClient(void*, LPPOINT) { return TRUE; }
int ShowCursor(BOOL show) { return show ? 0 : -1; }
