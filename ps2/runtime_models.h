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
  double TakeTransformSeconds();
  unsigned ProjectViewModel(GSGLOBAL* gs, CPlayer& player, RoomScene& scene, INDEX& activeWeapon);

private:
  void AppendModel(CModelObject& model, const CPlacement3D& placement,
                   const CameraTransform& camera, INDEX mipIndex,
                   RoomScene& scene, INDEX& trianglesLeft, COLOR color);
  void AppendModelTree(CModelObject& model, const CPlacement3D& placement,
                       const CameraTransform& camera, RoomScene& scene, INDEX& trianglesLeft,
                       unsigned depth, const FLOAT* mipFactor, INDEX coarser = 0,
                       bool requireBody = false, COLOR parentColor = 0xffffffffu);
  double transformSeconds = 0;
#ifdef SSPS2_MODEL_VU0
  struct alignas(16) ModelPoint {
    float x, y, z, w;
  };
  std::vector<ModelPoint> points;
  void TransformVu0(const FLOATmatrix3D& rotation, const FLOAT3D& position);
#else
  std::vector<FLOAT3D> points;
#endif
};
