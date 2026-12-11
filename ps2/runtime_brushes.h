#pragma once

#include "room_render.h"

class CEntity;

class RuntimeBrushes {
public:
  explicit RuntimeBrushes(GSGLOBAL* graphics) : graphics(graphics) {}
  ~RuntimeBrushes();

  void Reset();
  void TrimTextures();
  unsigned Project(CBrushSector& sector, const CameraTransform& camera, RoomTextureName textureName,
                   const std::vector<INDEX>& visibleSectors);

private:
  struct Brush {
    ULONG entityId;
    const CBrushMip* mip;
    std::vector<DrawSurface> surfaces;
  };

  GSGLOBAL* graphics;
  std::vector<std::unique_ptr<RoomTexture>> materials;
  std::vector<Brush> brushes;
  std::vector<CEntity*> localBrushes;
  std::size_t cachedMeshBytes = 0;
};
