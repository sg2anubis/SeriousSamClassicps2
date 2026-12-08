#pragma once

#include <Engine/Brushes/BrushArchive.h>
#include <Engine/Math/Matrix.h>

#include <vector>

#include "room_model.h"

struct RoomBrushTransform {
  FLOAT3D position;
  FLOATmatrix3D rotation;
  ULONG flags = 0;
  bool placed = false;
};

class RoomWorld {
public:
  CTString name;
  CBrushArchive brushes;
  COLOR backgroundColor = 0;
  RoomBrushTransform backgroundViewer;
  std::vector<RoomModelPlacement> models;

  void Read_t(const CTFileName& path, const std::vector<ULONG>& modelIds);
  const RoomBrushTransform& Transform_t(const CBrushSector& sector);
  std::vector<INDEX> BackgroundSectors();

private:
  void ReadPlacements_t(CTStream& stream, const std::vector<ULONG>& modelIds);
  std::vector<RoomBrushTransform> transforms;
};
