#pragma once

#include "room_render.h"

class RuntimeBrushes {
public:
  explicit RuntimeBrushes(GSGLOBAL* graphics) : graphics(graphics) {}
  ~RuntimeBrushes();

  void Reset();
  unsigned Project(CBrushSector& sector, const CameraTransform& camera, RoomTextureName textureName);

private:
  struct Brush {
    ULONG entityId;
    const CBrushMip* mip;
    std::vector<DrawSurface> surfaces;
  };

  GSGLOBAL* graphics;
  std::vector<std::unique_ptr<RoomTexture>> materials;
  std::vector<Brush> brushes;
  std::size_t cachedMeshBytes = 0;
};
