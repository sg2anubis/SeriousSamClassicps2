#include <Engine/Engine.h>
#include <GameMP/Game.h>

#include "pad_input.h"

namespace {

void SetAxis(CControls& controls, INDEX action, PS2PadAxis axis, float sensitivity, bool invert)
{
  auto& mapping = controls.ctrl_aaAxisActions[action];
  mapping.aa_iAxisAction = FIRST_JOYAXIS + axis;
  mapping.aa_fSensitivity = sensitivity;
  mapping.aa_bInvert = invert;
  mapping.aa_fAbsolute = 0;
}

void SetButton(CControls& controls, PS2PadButton button, const char* name, const char* symbol)
{
  auto& mapping = controls.AddButtonAction();
  mapping.ba_iFirstKey = FIRST_JOYBUTTON + button;
  mapping.ba_strName = name;
  mapping.ba_strCommandLineWhenPressed.PrintF("%s = 1;", symbol);
  mapping.ba_strCommandLineWhenReleased.PrintF("%s = 0;", symbol);
}

} // namespace

void PS2SetDefaultGameControls(CControls& controls)
{
  controls.DeleteAllButtonActions();
  controls.SwitchAxesToDefaults();
  controls.ctrl_bSmoothAxes = FALSE;
  SetAxis(controls, AXIS_MOVE_LR, PS2LeftX, 50, true);
  SetAxis(controls, AXIS_MOVE_FB, PS2LeftY, 50, true);
  SetAxis(controls, AXIS_TURN_LR, PS2RightX, 62, false);
  SetAxis(controls, AXIS_TURN_UD, PS2RightY, 58, true);
  controls.CalculateInfluencesForAllAxis();

  SetButton(controls, PS2Cross, "Jump", "ctl_bMoveUp");
  SetButton(controls, PS2Circle, "Duck", "ctl_bMoveDown");
  SetButton(controls, PS2Square, "Use", "ctl_bUse");
  SetButton(controls, PS2Triangle, "NETRICSA", "ctl_bComputer");
  SetButton(controls, PS2L3, "Save checkpoint", "gam_bQuickSave");
  SetButton(controls, PS2Select, "Load checkpoint", "gam_bQuickLoad");
  SetButton(controls, PS2R1, "Fire", "ctl_bFire");
  SetButton(controls, PS2R2, "Reload", "ctl_bReload");
  SetButton(controls, PS2L1, "Previous weapon", "ctl_bWeaponPrev");
  SetButton(controls, PS2L2, "Next weapon", "ctl_bWeaponNext");
}
