#include <Engine/Engine.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/World/World.h>

#include "runtime_render.h"
#include "room_render.h"

#include <gsTexManager.h>
#include <malloc.h>
#include <cmath>

namespace {

const CTFileName* EngineTextureName(const CBrushPolygonTexture& layer)
{
  const CTFileName& name = layer.bpt_toTexture.GetName();
  return name == "" ? nullptr : &name;
}

} // namespace

void RenderLoadedWorld(CWorld& world)
{
  const CTString path = _fnmApplicationPath + "runtime-view.txt";
  FILE* file = fopen(path, "r");
  if (!file) return;
  long sectorIndex;
  FLOAT3D eye;
  float heading, pitch;
  const int fields = fscanf(file, "%ld %f %f %f %f %f",
                            &sectorIndex, &eye(1), &eye(2), &eye(3), &heading, &pitch);
  fclose(file);
  const auto& sectors = world.wo_baBrushes.ba_apbsc;
  if (fields != 6 || sectorIndex < 0 || sectorIndex >= sectors.Count()
      || !std::isfinite(eye(1)) || !std::isfinite(eye(2)) || !std::isfinite(eye(3))
      || !std::isfinite(heading) || !std::isfinite(pitch)) {
    throw "runtime-view.txt requires sector x y z yaw pitch";
  }

  CBrushSector& sector = *sectors[sectorIndex];
  const CEntity* owner = sector.bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
  if (!owner) throw "engine brush sector has no owner";
  RoomBrushTransform transform{owner->GetPlacement().pl_PositionVector, owner->GetRotationMatrix()};
  const auto graphics = InitRoomGraphics();
  GSGLOBAL* const gs = graphics.get();
  std::vector<std::unique_ptr<RoomTexture>> materials;
  auto surfaces = LoadSurfaces(sector, transform, materials, EngineTextureName);
  const unsigned triangles = ProjectRoom(gs, MakeRoomCamera(gs, eye, heading, pitch), surfaces);
  if (triangles == 0) throw "the runtime camera has no visible textured triangles";

  UBYTE red, green, blue;
  ColorToRGB(world.wo_colBackground, red, green, blue);
  for (int frame = 0; frame < 180; ++frame) {
    gsKit_clear(gs, GS_SETREG_RGBAQ(red, green, blue, 0x80, 0));
    DrawRoomSurfaces(gs, surfaces);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);
    if (frame == 0) {
      TraceRoom("SSPS2 LIVE: presenting sector %ld, %u triangles, %lu textures, EE heap %ld B",
                sectorIndex, triangles, static_cast<unsigned long>(materials.size()),
                static_cast<long>(mallinfo().uordblks));
    }
  }
  gsKit_finish();
  for (const auto& material : materials) gsKit_TexManager_free(gs, &material->texture);
  TraceRoom("SSPS2 LIVE: PASS, 180 frames from CWorld");
}
