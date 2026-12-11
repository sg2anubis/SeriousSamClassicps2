#include <Engine/StdH.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Brushes/Brush.h>
#include <Engine/Entities/Entity.h>
#include <Engine/Math/Geometry.h>
#include <Engine/World/World.h>

#include "runtime_brushes.h"

#include <dmaKit.h>
#include <gsTexManager.h>
#include <algorithm>
#include <cmath>
#include <iterator>

unsigned ProjectCourtyardRamp(GSGLOBAL* gs, const CameraTransform& camera,
                              std::vector<DrawSurface>& surfaces);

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
  cachedMeshBytes = 0;
}

void RuntimeBrushes::TrimTextures()
{
  constexpr unsigned BrushStagingBudget = 192 * 1024;
  ReleaseUploadedRoomTextures(materials, BrushStagingBudget);
}

unsigned RuntimeBrushes::Project(CBrushSector& sector, const CameraTransform& camera,
                                 RoomTextureName textureName,
                                 const std::vector<INDEX>& visibleSectors)
{
  constexpr std::size_t maxCachedMeshBytes = 512 * 1024;
  FLOATmatrix3D identity;
  MakeRotationMatrixFast(identity, ANGLE3D(0, 0, 0));
  const RoomBrushTransform local{FLOAT3D(0, 0, 0), identity};
  const float horizontal = graphics->Width * 0.5f / camera.focal;
  const float vertical = graphics->Height * 0.5f / camera.focal;
  unsigned triangles = 0;
  localBrushes.clear();
  const auto collect = [&](CBrushSector& source) {
    FOREACHDSTOFSRC(source.bsc_rsEntities, CEntity, en_rdSectors, entity)
      if (entity->GetRenderType() == CEntity::RT_BRUSH
          && !(entity->en_ulFlags & (ENF_ZONING | ENF_BACKGROUND | ENF_DELETED | ENF_HIDDEN))
          && std::find(localBrushes.begin(), localBrushes.end(), &*entity) == localBrushes.end()) {
        localBrushes.push_back(&*entity);
      }
    ENDFOR
  };
  collect(sector);
  const auto& worldSectors = sector.bsc_pbmBrushMip->bm_pbrBrush->br_penEntity->GetWorld()->wo_baBrushes.ba_apbsc;
  for (const INDEX index : visibleSectors) {
    if (index != sector.bsc_iInWorld) collect(*worldSectors[index]);
  }
  for (CEntity* entity : localBrushes) {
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
    // A distant static brush can be a large section of the level, such as a ramp.
    const bool distantMover = (entity->en_ulPhysicsFlags & EPF_MOVABLE) && point(3) - radius > 80.0f;
    if (farDepth <= 0.1f || distantMover
        || std::fabs(point(1)) > farDepth * horizontal + radius
        || std::fabs(point(2)) > farDepth * vertical + radius) continue;

    auto cached = std::find_if(brushes.begin(), brushes.end(), [&](const Brush& item) {
      return item.entityId == entity->en_ulID && item.mip == mip;
    });
    std::vector<DrawSurface> transientSurfaces;
    if (cached == brushes.end()) {
      for (INDEX i = 0; i < mip->bm_abscSectors.Count(); ++i) {
        auto batch = LoadSurfaces(mip->bm_abscSectors[i], local, materials, textureName, true, BrushLayers::Layered);
        transientSurfaces.insert(transientSurfaces.end(), std::make_move_iterator(batch.begin()),
                        std::make_move_iterator(batch.end()));
      }
    }

    const bool courtyardRamp = entity->en_ulID == 14 && sector.bsc_iInWorld == 54
      && stricmp(entity->GetWorld()->wo_fnmFileName, "Levels/01_Hatshepsut.wld") == 0;
    auto* surfaces = cached == brushes.end() ? &transientSurfaces : &cached->surfaces;
    if (cached == brushes.end()) {
      std::size_t meshBytes = sizeof(Brush) + transientSurfaces.capacity() * sizeof(DrawSurface);
      for (const auto& surface : transientSurfaces) {
        meshBytes += surface.mesh.capacity() * sizeof(RoomVertex);
      }
      if (meshBytes <= maxCachedMeshBytes - cachedMeshBytes) {
        if (courtyardRamp) {
          meshBytes += CacheCourtyardRamp(transientSurfaces, maxCachedMeshBytes - cachedMeshBytes - meshBytes);
        }
        brushes.push_back({entity->en_ulID, mip, std::move(transientSurfaces)});
        surfaces = &brushes.back().surfaces;
        cachedMeshBytes += meshBytes;
      }
      // The sector owns the texture data until Reset(), including textures for
      // uncached meshes. Reading those textures again each frame stalls on I/O.
    }
    const auto inverse = !rotation;
    const CameraTransform localCamera{(camera.eye - placement.pl_PositionVector) * inverse,
                                      camera.right * inverse, camera.up * inverse,
                                      camera.forward * inverse, camera.focal};

#if defined(SSPS2_CAPTURE_LIBRW_RAMP)
    static bool exported = false;
    if (courtyardRamp && !exported) {
      for (auto& surface : *surfaces) {
        if (surface.centeredMesh.empty()) continue;
        const auto& material = *surface.material;
        if (!material.pixels) continue;
        FILE* file = fopen("host:ramp-capture.bin", "wb");
        if (!file) { TraceRoom("RW CAPTURE OPEN FAILED"); break; }
        const auto& texture = material.texture;
        const unsigned header[] = {static_cast<unsigned>(surface.centeredMesh.size()),
          static_cast<unsigned>(texture.Width), static_cast<unsigned>(texture.Height),
          static_cast<unsigned>(texture.PSM == GS_PSM_T8)};
        fwrite(header, sizeof(header), 1, file);
        const float invFocal = 1.0f / localCamera.focal;
        const float view[] = {graphics->Width * 0.5f * invFocal, graphics->Height * 0.5f * invFocal};
        fwrite(view, sizeof(view), 1, file);
        for (const auto& vertex : surface.centeredMesh) {
          const auto point = localCamera.ToCamera(vertex.point - localCamera.eye);
          const float data[] = {point(1), point(2), point(3),
            vertex.s / material.mexWidth, vertex.t / material.mexHeight};
          fwrite(data, sizeof(data), 1, file);
        }
        const auto count = header[1] * header[2];
        if (header[3]) {
          const auto* indices = reinterpret_cast<const u8*>(texture.Mem);
          const auto* palette = reinterpret_cast<const u32*>(texture.Clut);
          for (unsigned i = 0; i < count; ++i) {
            const auto rgb = palette[indices[i]] | 0xff000000u;
            fwrite(&rgb, sizeof(rgb), 1, file);
          }
        } else {
          const auto* pixels = reinterpret_cast<const u16*>(texture.Mem);
          for (unsigned i = 0; i < count; ++i) {
            const auto p = pixels[i];
            const auto rgb = 0xff000000u | ((p & 31u) << 3)
              | ((p & 992u) << 6) | ((p & 31744u) << 9);
            fwrite(&rgb, sizeof(rgb), 1, file);
          }
        }
        const bool complete = !ferror(file);
        exported = fclose(file) == 0 && complete;
        if (exported) TraceRoom("RW CAPTURE DONE %u", header[0]);
        break;
      }
    }

#endif
    const unsigned projected = courtyardRamp ? ProjectCourtyardRamp(graphics, localCamera, *surfaces)
      : ProjectRoom(graphics, localCamera, *surfaces, nullptr, 0,
                                           RoomDepth::World, 0.12f, RoomOutput::Immediate);
    triangles += projected;
  }
  return triangles;
}
