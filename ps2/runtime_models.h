#pragma once

#include "room_render.h"

class CEntity;
class CPlayer;
class CModelObject;
class CPlacement3D;

class RuntimeModels {
public:
  unsigned Project(GSGLOBAL* gs, const CameraTransform& camera, CBrushSector& sector,
                   CEntity* viewer, RoomScene& scene);
  unsigned ProjectViewModel(GSGLOBAL* gs, CPlayer& player, RoomScene& scene, INDEX& activeWeapon);

private:
  void AppendModel(CModelObject& model, const CPlacement3D& placement, INDEX mipIndex,
                   RoomScene& scene, INDEX& trianglesLeft);
  void AppendViewModel(CModelObject& model, const CPlacement3D& placement,
                       RoomScene& scene, INDEX& trianglesLeft, unsigned depth);
  std::vector<FLOAT3D> points;
};
