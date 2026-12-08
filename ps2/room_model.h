#pragma once

#include <Engine/Base/FileName.h>
#include <Engine/Math/Matrix.h>

#include <vector>

struct RoomVertex {
  FLOAT3D point;
  float s, t;
};

struct RoomModelPlacement {
  ULONG id;
  CTFileName filename;
  CTFileName texture;
  FLOAT3D position;
  FLOATmatrix3D rotation;
  FLOAT3D stretch;
  ULONG colorMask;
};

RoomModelPlacement ReadRoomModelPlacement_t(CTStream& stream, ULONG id,
                                            const FLOAT3D& position,
                                            const FLOATmatrix3D& rotation);
std::vector<RoomVertex> ReadRoomModelMesh_t(const RoomModelPlacement& placement);
