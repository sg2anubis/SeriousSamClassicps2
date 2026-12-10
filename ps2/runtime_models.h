#pragma once

#include "room_render.h"

class CEntity;
class CPlayer;
class CModelObject;
class CPlacement3D;

class RuntimeModels {
public:
  unsigned Project(GSGLOBAL* gs, const CameraTransform& camera, CBrushSector& sector,
                   CEntity* viewer, RoomScene& scene, CEntity* priorityActor);
  unsigned ProjectViewModel(GSGLOBAL* gs, CPlayer& player, RoomScene& scene, INDEX& activeWeapon);

private:
  void AppendModel(CModelObject& model, const CPlacement3D& placement, INDEX mipIndex,
                   RoomScene& scene, INDEX& trianglesLeft);
  void AppendModelTree(CModelObject& model, const CPlacement3D& placement,
                       RoomScene& scene, INDEX& trianglesLeft, unsigned depth, const FLOAT* mipFactor, INDEX coarser = 0,
                       bool requireBody = false);
  std::vector<FLOAT3D> points;
};
