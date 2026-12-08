#include <GameMP/StdAfx.h>

#include <Engine/Base/Input.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/Math/Geometry.h>
#include <Engine/Network/Network.h>
#include <Engine/World/World.h>

#include "runtime_render.h"
#include "room_render.h"
#include "pad_input.h"

#include <dmaKit.h>
#include <gsTexManager.h>
#include <malloc.h>
#include <unistd.h>
#include <cmath>

namespace {

const CTFileName* EngineTextureName(const CBrushPolygonTexture& layer)
{
  const auto* data = static_cast<const CTextureData*>(layer.bpt_toTexture.GetData());
  if (data && data->td_ptegEffect) {
    return data->td_ptdBaseTexture ? &data->td_ptdBaseTexture->GetName() : nullptr;
  }
  const CTFileName& name = layer.bpt_toTexture.GetName();
  return name == "" ? nullptr : &name;
}

class RuntimeSectorRenderer {
public:
  ~RuntimeSectorRenderer()
  {
    gsKit_finish();
    ClearSector();
  }

  GSGLOBAL* Graphics() const { return graphics.get(); }
  std::size_t TextureCount() const { return materials.size(); }

  void SetSector(CBrushSector* sector)
  {
    if (sector == current) return;
    ClearSector();
    current = sector;
    if (!sector) return;
    const CEntity* owner = sector->bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
    if (!owner) throw "engine brush sector has no owner";
    RoomBrushTransform transform{owner->GetPlacement().pl_PositionVector, owner->GetRotationMatrix()};
    surfaces = LoadSurfaces(*sector, transform, materials, EngineTextureName);
  }

  unsigned Project(const CameraTransform& camera)
  {
    for (auto& surface : surfaces) surface.vertices.clear();
    return ProjectRoom(graphics.get(), camera, surfaces);
  }

  void Present(COLOR color)
  {
    UBYTE red, green, blue;
    ColorToRGB(color, red, green, blue);
    GSGLOBAL* const gs = graphics.get();
    gsKit_clear(gs, GS_SETREG_RGBAQ(red, green, blue, 0x80, 0));
    DrawRoomSurfaces(gs, surfaces);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);
  }

private:
  void ClearSector()
  {
    if (materials.empty()) return;
    dmaKit_wait_fast();
    for (const auto& material : materials) gsKit_TexManager_free(graphics.get(), &material->texture);
    surfaces.clear();
    materials.clear();
  }

  RoomGraphics graphics = InitRoomGraphics(512 * 1024, 64 * 1024);
  CBrushSector* current = nullptr;
  std::vector<std::unique_ptr<RoomTexture>> materials;
  std::vector<DrawSurface> surfaces;
};

CBrushSector* FindCameraSector(CEntity& viewer, const FLOAT3D& position)
{
  CBrushSector* sector = viewer.GetSectorFromPoint(position);
  if (sector) return sector;
  const auto& sectors = viewer.GetWorld()->wo_baBrushes.ba_apbsc;
  for (INDEX i = 0; i < sectors.Count(); ++i) {
    sector = sectors[i];
    const auto* owner = sector->bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
    if (owner && (owner->en_ulFlags & ENF_ZONING)
        && sector->bsc_boxBoundingBox.TouchesSphere(position, 0.01f)
        && sector->bsc_bspBSPTree.bt_pbnRoot
        && sector->bsc_bspBSPTree.TestSphere(FLOATtoDOUBLE(position), 0.01) >= 0) {
      return sector;
    }
  }
  return nullptr;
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

  RuntimeSectorRenderer renderer;
  renderer.SetSector(sectors[sectorIndex]);
  const unsigned triangles = renderer.Project(MakeRoomCamera(renderer.Graphics(), eye, heading, pitch));
  if (triangles == 0) throw "the runtime camera has no visible textured triangles";

  for (int frame = 0; frame < 180; ++frame) {
    renderer.Present(world.wo_colBackground);
    if (frame == 0) {
      TraceRoom("SSPS2 LIVE: presenting sector %ld, %u triangles, %lu textures, EE heap %ld B",
                sectorIndex, triangles, static_cast<unsigned long>(renderer.TextureCount()),
                static_cast<long>(mallinfo().uordblks));
    }
  }
  TraceRoom("SSPS2 LIVE: PASS, 180 frames from CWorld");
}

void PlayLoadedSession(CGame& game)
{
  _pInput->EnableInput(static_cast<HWND>(nullptr));
  if (!PS2PadPortOpen(0)) throw "could not open PS2 pad port 1";
  RuntimeSectorRenderer renderer;
  GSGLOBAL* const gs = renderer.Graphics();
  const auto focal = MakeRoomCamera(gs, FLOAT3D(0, 0, 0), 0, 0).focal;
  unsigned frames = 0;
  INDEX previousSector = -1;
  CPlacement3D lastView;
  auto* const input = game.gm_lpLocalPlayers[0].lp_pplsPlayerSource;
  if (!input) throw "the game has no local player input source";
  TraceRoom("SSPS2 PLAY: input ready");

  while (game.gm_bGameOn) {
    _pTimer->HandleTimerHandlers();
    game.GameMainLoop();
    if (_pInput->GetButtonState(FIRST_JOYBUTTON + PS2Start)) break;
    auto* const player = static_cast<CPlayer*>(_pNetwork->GetLocalPlayerEntity(input));
    if (!player || (frames == 0 && game.GetLivePlayersCount() != 1)) {
      renderer.Present(C_BLACK);
      continue;
    }

    CPlacement3D view;
    player->GetLerpedAbsoluteViewPlacement(view);
    CEntity* viewer = player->GetViewEntity();
    if (player->m_penCamera != nullptr) {
      viewer = player->m_penCamera.ep_pen;
      view = viewer->GetLerpedPlacement();
    }
    if (!viewer) viewer = player;
    player->ListenFromEntity(viewer, view);
    _pSound->UpdateSounds();
    _pSound->MixSounds();

    auto* const sector = FindCameraSector(*viewer, view.pl_PositionVector);
    renderer.SetSector(sector);
    FLOATmatrix3D rotation;
    MakeRotationMatrixFast(rotation, view.pl_OrientationAngle);
    const CameraTransform camera{view.pl_PositionVector, FLOAT3D(1, 0, 0) * rotation,
                                 FLOAT3D(0, 1, 0) * rotation, FLOAT3D(0, 0, -1) * rotation, focal};
    const unsigned triangles = renderer.Project(camera);
    renderer.Present(viewer->GetWorld()->wo_colBackground);
    if (triangles > 0) {
      if (frames == 0 || sector->bsc_iInWorld != previousSector) {
        TraceRoom("SSPS2 PLAY: presenting sector %ld, %u triangles, %lu textures at %.2f %.2f %.2f",
                  sector->bsc_iInWorld, triangles, static_cast<unsigned long>(renderer.TextureCount()),
                  static_cast<double>(camera.eye(1)), static_cast<double>(camera.eye(2)),
                  static_cast<double>(camera.eye(3)));
        previousSector = sector->bsc_iInWorld;
      }
      lastView = view;
      ++frames;
    }
  }
  if (frames == 0) throw "no textured frames from the player camera";
  _pInput->DisableInput();
  TraceRoom("SSPS2 PLAY: rendered %u frames from the game camera, final pose %.2f %.2f %.2f yaw %.1f",
            frames, static_cast<double>(lastView.pl_PositionVector(1)),
            static_cast<double>(lastView.pl_PositionVector(2)),
            static_cast<double>(lastView.pl_PositionVector(3)),
            static_cast<double>(lastView.pl_OrientationAngle(1)));
}
