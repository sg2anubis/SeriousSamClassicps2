#pragma once

#include "room_render.h"

class CEntity;
class CPlacement3D;
class CWorld;

class RuntimeParticles {
public:
  explicit RuntimeParticles(GSGLOBAL* graphics) : graphics(graphics) {}
  ~RuntimeParticles();
  void Reset();
  void TrimTextures();
  void PreloadHatshepsutImpactTextures();
  unsigned Draw(CWorld& world, CEntity& viewer, CEntity& player, const CPlacement3D& placement, float focal,
                const std::vector<INDEX>& sectors, CEntity* backgroundViewer);

private:
  GSGLOBAL* graphics;
  std::vector<std::unique_ptr<RoomTexture>> materials;
  std::vector<CEntity*> candidates;
};
