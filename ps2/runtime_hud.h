#pragma once

#include "room_render.h"

class CPlayer;

class RuntimeHud {
public:
  explicit RuntimeHud(GSGLOBAL* graphics) : graphics(graphics) {}
  ~RuntimeHud();

  unsigned Draw(CPlayer& player);

private:
  GSGLOBAL* graphics;
  std::vector<std::unique_ptr<RoomTexture>> materials;
};
