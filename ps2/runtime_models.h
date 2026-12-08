#pragma once

#include "room_render.h"

class CEntity;

class RuntimeModels {
public:
  unsigned Project(GSGLOBAL* gs, const CameraTransform& camera, CBrushSector& sector,
                   CEntity* viewer, RoomScene& scene);

private:
  std::vector<FLOAT3D> points;
};
