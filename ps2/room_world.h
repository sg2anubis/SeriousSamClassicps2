#pragma once

#include <Engine/Brushes/BrushArchive.h>
#include <Engine/Math/Matrix.h>

#include <vector>

struct RoomBrushTransform {
  FLOAT3D position;
  FLOATmatrix3D rotation;
  bool placed = false;
};

class RoomWorld {
public:
  CTString name;
  CBrushArchive brushes;

  void Read_t(const CTFileName& path);
  const RoomBrushTransform& Transform_t(const CBrushSector& sector);

private:
  void ReadPlacements_t(CTStream& stream);
  std::vector<RoomBrushTransform> transforms;
};
