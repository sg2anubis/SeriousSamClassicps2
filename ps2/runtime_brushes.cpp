#include <Engine/StdH.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Brushes/Brush.h>
#include <Engine/Entities/Entity.h>
#include <Engine/Math/Geometry.h>

#include "runtime_brushes.h"

#include <dmaKit.h>
#include <gsTexManager.h>
#include <algorithm>
#include <cmath>
#include <iterator>

RuntimeBrushes::~RuntimeBrushes()
{
  Reset();
}

void RuntimeBrushes::Reset()
{
  if (!materials.empty()) dmaKit_wait_fast();
  brushes.clear();
  for (const auto& material : materials) {
    gsKit_TexManager_free(graphics, &material->texture);
  }
  materials.clear();
}

unsigned RuntimeBrushes::Project(CBrushSector& sector, const CameraTransform& camera,
                                 RoomTextureName textureName)
{
  constexpr std::size_t maxBrushes = 12;
  const float horizontal = graphics->Width * 0.5f / camera.focal;
  const float vertical = graphics->Height * 0.5f / camera.focal;
  unsigned triangles = 0;
  FOREACHDSTOFSRC(sector.bsc_rsEntities, CEntity, en_rdSectors, entity)
    if (entity->GetRenderType() != CEntity::RT_BRUSH
        || (entity->en_ulFlags & (ENF_ZONING | ENF_BACKGROUND | ENF_DELETED | ENF_HIDDEN))) continue;
    CBrush3D* const brush = entity->GetBrush();
    if (!brush || brush->br_lhBrushMips.IsEmpty()) continue;
    CBrushMip* const mip = brush->GetFirstMip();
    if (!mip->bm_abscSectors.Count()) continue;

    const auto placement = entity->GetLerpedPlacement();
    const float radius = entity->en_fSpatialClassificationRadius;
    if (radius <= 0.0f) continue;
    FLOATmatrix3D rotation;
    MakeRotationMatrixFast(rotation, placement.pl_OrientationAngle);
    const auto center = entity->en_boxSpatialClassification.Center() * rotation + placement.pl_PositionVector;
    const auto point = camera.ToCamera(center - camera.eye);
    const float farDepth = point(3) + radius;
    if (farDepth <= 0.1f || point(3) - radius > 80.0f
        || std::fabs(point(1)) > farDepth * horizontal + radius
        || std::fabs(point(2)) > farDepth * vertical + radius) continue;

    auto cached = std::find_if(brushes.begin(), brushes.end(), [&](const Brush& item) {
      return item.entityId == entity->en_ulID && item.mip == mip;
    });
    if (cached == brushes.end()) {
      if (brushes.size() == maxBrushes) continue;
      FLOATmatrix3D identity;
      MakeRotationMatrixFast(identity, ANGLE3D(0, 0, 0));
      const RoomBrushTransform local{FLOAT3D(0, 0, 0), identity};
      std::vector<DrawSurface> surfaces;
      for (INDEX i = 0; i < mip->bm_abscSectors.Count(); ++i) {
        auto batch = LoadSurfaces(mip->bm_abscSectors[i], local, materials, textureName);
        surfaces.insert(surfaces.end(), std::make_move_iterator(batch.begin()),
                        std::make_move_iterator(batch.end()));
      }
      brushes.push_back({entity->en_ulID, mip, std::move(surfaces)});
      cached = brushes.end() - 1;
    }

    const auto inverse = !rotation;
    const CameraTransform localCamera{(camera.eye - placement.pl_PositionVector) * inverse,
                                      camera.right * inverse, camera.up * inverse,
                                      camera.forward * inverse, camera.focal};
    triangles += ProjectRoom(graphics, localCamera, cached->surfaces, nullptr, 0,
                             RoomDepth::World, 0.12f, RoomOutput::Immediate);
  ENDFOR
  return triangles;
}

