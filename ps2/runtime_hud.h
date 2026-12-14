#pragma once

#include "room_render.h"

class CPlayer;
class CPlacement3D;

struct RuntimeHudView {
  CPlayer& player;
  const CPlacement3D& placement;
  float focal;
  unsigned fps;
  unsigned worstFrameMs = 0;
  unsigned busyMs = 0;
  const char* diagnostic = nullptr;
  const char* effects = nullptr;
  bool vu1Projection = false;
  bool cinematic = false;
  bool widescreen = false;
  COLOR fade = 0;
};

class RuntimeHud {
public:
  explicit RuntimeHud(GSGLOBAL* graphics) : graphics(graphics) {}
  ~RuntimeHud();

  void Reset();
  void PrepareFonts();
  void TrimTextures();
  unsigned Draw(const RuntimeHudView& view);

private:
  GSGLOBAL* graphics;
  std::vector<std::unique_ptr<RoomTexture>> materials;
};
