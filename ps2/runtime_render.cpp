#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
#include "experiments/librw/courtyard-capture.h"
#endif
#include <GameMP/StdAfx.h>
#define DECL_DLL
#include <Entities/Camera.h>
#include <Entities/Common/Particles.h>
#undef DECL_DLL

#include <Engine/Base/Input.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/Entities/EntityClass.h>
#include <Engine/Entities/EntityProperties.h>
#include <Engine/Light/LensFlares.h>
#include <Engine/Light/LightSource.h>
#include <Engine/Math/Geometry.h>
#include <Engine/Network/Network.h>
#include <Engine/Network/PS2GameLoopTiming.h>
#include <Engine/Sound/SoundData.h>
#include "slow_frame.h"
#include "graphics_guard.h"
#include "music_stream.h"
#include "heap_trace.h"
void PreserveRun(const char*);
#include "spu_effects.h"
bool PS2UsbPending();
#include <debug.h>
#include <Engine/Templates/Stock_CSoundData.h>
#include <Engine/World/World.h>
#include <Engine/World/WorldRayCasting.h>

#include "runtime_render.h"
#include <Engine/Sound/PS2VoiceBudget.h>
#include "runtime_models.h"
#include "runtime_particles.h"
#include "runtime_hud.h"
#include "DataPath.h"
#include "runtime_brushes.h"
#include "room_render.h"
#include "pad_input.h"

#include <dmaKit.h>
#include <gsTexManager.h>
#include <gsInline.h>
#include <malloc.h>
#include <unistd.h>
#include <algorithm>
#include <cmath>

extern CTimerValue ps2MoverTime;
extern CTimerValue ps2WorldClipTime;
extern unsigned ps2WorldClipCalls;

extern bool ps2ReuseStaticBrushProjection;
extern unsigned ps2BrushProjections;
extern unsigned ps2BrushProjectionReuses;
extern bool ps2RejectSweepsOutsidePolygonPlane;
extern bool ps2UseFloatCollisionSqrt;
extern unsigned ps2BrushPolygonSweeps;
extern unsigned ps2BrushPlaneRejectCandidates;
extern unsigned ps2AuthoritativeTicks;
extern unsigned ps2PredictedTicks;
extern bool ps2KeepViewModelTextures;
extern bool ps2TraceDoorwayPack;
extern bool ps2TraceSector33Entry;
extern bool ps2Sector33Prewarm;
bool ps2AutoStartPoolPrefetch = true;
extern bool ps2CapServerFrame;
bool ps2CombatPacing = true;
unsigned ps2TimerTicksDropped = 0;
extern unsigned ps2FrameTicks, ps2DeferredFrames;
extern unsigned ps2ServerCappedFrames;
extern unsigned ps2ServerTicksDropped;
extern INDEX ps2ServerActionsThisFrame;
extern bool ps2ServerFrameAlreadyCapped;
bool ps2CombatAudio = true;
unsigned ps2GameHitchThresholdUs = 200000;

namespace {

// Keep the worst frame from each route section in RAM. Trace output itself
// can block, so write the snapshots when gameplay exits.
struct GraphicsStatus {
  unsigned vif, gif, vifQwords, gifQwords;
};

GraphicsStatus ReadGraphicsStatus()
{
  return {*reinterpret_cast<volatile const u32*>(0x10003c00),
          *reinterpret_cast<volatile const u32*>(0x10003020),
          *reinterpret_cast<volatile const u32*>(0x10009020),
          *reinterpret_cast<volatile const u32*>(0x1000a020)};
}

struct HitchFrame {
  double total = 0;
  double tick, game, mover, clip, sound, sectorLoad, room, effects, submit, flip;
  INDEX sector;
  unsigned frame, reads, decodes, clips;
  GraphicsStatus beforeSubmit, afterSubmit;
  RoomTextureTiming textures;
};

unsigned Microseconds(double seconds)
{
  return static_cast<unsigned>(seconds * 1000000.0 + 0.5);
}

void TraceHitch(const char* section, const HitchFrame& frame)
{
  if (frame.total <= 0) return;
  TraceRoom("SSPS2 HITCH: %s frame %u sector %ld total %u us, tick %u, game %u (mover %u, clip %u/%u), sound %u, sector load %u, room %u, effects %u, submit %u, flip %u, packed reads %u, decodes %u",
            section, frame.frame, static_cast<long>(frame.sector), Microseconds(frame.total),
            Microseconds(frame.tick), Microseconds(frame.game), Microseconds(frame.mover),
            Microseconds(frame.clip), frame.clips, Microseconds(frame.sound),
            Microseconds(frame.sectorLoad), Microseconds(frame.room), Microseconds(frame.effects),
            Microseconds(frame.submit), Microseconds(frame.flip), frame.reads, frame.decodes);
  if (frame.textures.fallbackUs || frame.textures.uploads) {
    const auto& t = frame.textures;
    TraceRoom("SSPS2 HITCH TEX: %s fallback %u us, open %u, input %u, bind %u, inline queue drains %u, uploads %u",
              section, t.fallbackUs, t.openUs, t.inputUs, t.bindUs, t.drainsUs, t.uploads);
  }
  for (const auto snapshot : {frame.beforeSubmit, frame.afterSubmit}) {
    TraceRoom("SSPS2 HITCH GS: VIF1 %08x GIF %08x D1QWC %u D2QWC %u",
              snapshot.vif, snapshot.gif, snapshot.vifQwords, snapshot.gifQwords);
  }
}

const CTFileName* EngineTextureName(const CBrushPolygonTexture& layer)
{
  const auto* data = static_cast<const CTextureData*>(layer.bpt_toTexture.GetData());
  if (data && data->td_ptegEffect) {
    return data->td_ptdBaseTexture ? &data->td_ptdBaseTexture->GetName() : nullptr;
  }
  const CTFileName& name = layer.bpt_toTexture.GetName();
  return name == "" ? nullptr : &name;
}

struct SkyFlare {
  CEntityPointer entity;
  float opacity = 0.0f;
  TIME lastUpdate = 0.0f;
  TIME nextVisibilityCheck = 0.0f;
  bool visible = false;
};

void DrawFlareQuad(GSGLOBAL* gs, GSTEXTURE& texture, float centerX, float centerY,
                   float width, float height, ANGLE angle, gs_rgbaq color)
{
  constexpr unsigned order[] = {0, 1, 2, 0, 2, 3};
  constexpr float u[] = {0.0f, 0.0f, 1.0f, 1.0f};
  constexpr float v[] = {0.0f, 1.0f, 1.0f, 0.0f};
  const float c = CosFast(angle);
  const float s = SinFast(angle);
  GSPRIMSTQPOINT vertices[6];
  for (unsigned i = 0; i < 6; ++i) {
    const unsigned corner = order[i];
    const float x = (u[corner] - 0.5f) * width;
    const float y = (v[corner] - 0.5f) * height;
    vertices[i].xyz2 = vertex_to_XYZ2(gs, centerX + x * c - y * s, centerY + x * s + y * c, 0);
    vertices[i].stq = vertex_to_STQ(u[corner], v[corner]);
    vertices[i].rgbaq = color;
  }
  EnsureRoomQueueSpace(gs, sizeof(vertices));
  gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &texture, 6, vertices);
}

class RuntimeSectorRenderer {
public:
  explicit RuntimeSectorRenderer(bool portals) : usePortals(portals) {}

  ~RuntimeSectorRenderer()
  {
    TraceExitStage("wait_for_gs");
    gsKit_finish();
    if (poolZoneReserved) {
      TraceExitStage("clear_pool_reads");
      ReleasePool();
    }
    TraceExitStage("release_render_resources");
    ClearSector();
    ClearViewModel();
  }

  GSGLOBAL* Graphics() const { return graphics.get(); }
  unsigned FlareSources() const { return static_cast<unsigned>(skyFlares.size()); }
  std::size_t TextureCount() const {
    return std::count_if(scene.materials.begin(), scene.materials.end(),
                         [](const auto& material) { return material->texture.Width != 0; });
  }

  void ResetWorld()
  {
    ClearSector();
    ClearViewModel();
    hud.Reset();
    skyFlares.clear();
    if (poolPrefetchStarted) ReleasePool();
    ClearSector33Prewarm();
    poolPrefetchStarted = false;
    poolZoneBytes = 0;
    poolDoorBytes = 0;
    poolDoorLeadUs = 0;
    poolDoorSeen = false;
    poolAsync = false;
    poolZoneMicroseconds = 0;
    tracedSkyFlare = false;
    current = nullptr;
    backgroundViewer = nullptr;
    worldName = "";
  }

  void SetWorld(CWorld& world)
  {
    if (world.wo_fnmFileName == worldName && backgroundViewer == world.GetBackgroundViewer()) return;
    ResetWorld();
    worldName = world.wo_fnmFileName;
    backgroundViewer = world.GetBackgroundViewer();
    if (usePortals && stricmp(worldName, "Levels/01_Hatshepsut.wld") == 0) {
      hud.PrepareFonts();
      particles.PreloadHatshepsutImpactTextures();
    }
    if (!usePortals || !backgroundViewer) return;
    FOREACHINDYNAMICCONTAINER(world.wo_cenEntities, CEntity, candidate) {
      if (!(candidate->en_ulFlags & ENF_BACKGROUND)) continue;
      auto* light = candidate->GetLightSource();
      if (light && light->ls_plftLensFlare) skyFlares.push_back({&*candidate});
    }
    if (!skyFlares.empty()) TraceRoom("SSPS2 SKY: %u authored flare lights",
                                      static_cast<unsigned>(skyFlares.size()));
    const auto eye = FLOATtoDOUBLE(backgroundViewer->GetPlacement().pl_PositionVector);
    const auto& sectors = world.wo_baBrushes.ba_apbsc;
    const auto ownerOf = [](const CBrushSector& sector) {
      return sector.bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
    };
    const auto isBackground = [&](const CBrushSector& sector) {
      const auto* owner = ownerOf(sector);
      return owner && (owner->en_ulFlags & ENF_BACKGROUND)
        && !(owner->en_ulFlags & (ENF_DELETED | ENF_HIDDEN))
        && sector.bsc_pbmBrushMip == sector.bsc_pbmBrushMip->bm_pbrBrush->GetFirstMip();
    };
    std::vector<CBrushSector*> connected;
    for (INDEX i = 0; i < sectors.Count(); ++i) {
      auto* sector = sectors[i];
      if (isBackground(*sector) && sector->bsc_bspBSPTree.bt_pbnRoot
          && sector->bsc_bspBSPTree.TestSphere(eye, 0.01) >= 0) connected.push_back(sector);
    }
    const auto seeds = connected.size();
    // Sky volumes can be split into bands. The viewer's own sector may
    // contain only a thin strip around the horizon.
    for (std::size_t i = 0; i < connected.size(); ++i) {
      FOREACHINSTATICARRAY(connected[i]->bsc_abpoPolygons, CBrushPolygon, polygon) {
        if (!(polygon->bpo_ulFlags & BPOF_PORTAL)) continue;
        FOREACHDSTOFSRC(polygon->bpo_rsOtherSideSectors, CBrushSector, bsc_rdOtherSidePortals, next)
          if (isBackground(*next)
              && std::find(connected.begin(), connected.end(), &*next) == connected.end()) {
            connected.push_back(&*next);
          }
        ENDFOR
      }
    }
    if (!connected.empty()) {
      scene.background.push_back({connected.front()->bsc_iInWorld, {}});
      auto& surfaces = scene.background.back().surfaces;
      for (auto* sector : connected) {
        const auto* owner = ownerOf(*sector);
        const RoomBrushTransform transform{owner->GetPlacement().pl_PositionVector, owner->GetRotationMatrix()};
        for (auto& surface : LoadSurfaces(*sector, transform, scene.materials, EngineTextureName,
                                          true, BrushLayers::Background)) {
          surfaces.push_back(std::move(surface));
        }
      }
      const auto drawOrder = [&](const DrawSurface& surface) {
        const unsigned blend = world.wo_atbTextureBlendings[surface.style.blend].tb_ubBlendingType;
        if (blend != STXF_BLEND_ALPHA && blend != STXF_BLEND_ADD) return 0u;
        return surface.style.layer + 1;
      };
      std::stable_sort(surfaces.begin(), surfaces.end(), [&](const DrawSurface& left, const DrawSurface& right) {
        return drawOrder(left) < drawOrder(right);
      });
    }
    TraceRoom("SSPS2 SKY: %u connected sectors from %u viewer sectors",
              static_cast<unsigned>(connected.size()), static_cast<unsigned>(seeds));
  }

  void ReservePool()
  {
    ReservePackedRoomZone();
    poolZoneReserved = true;
  }

  void ReleasePool()
  {
    if (!poolZoneReserved) return;
    const bool trace = RoomDiagnosticsEnabled();
    const auto heapBefore = trace ? mallinfo().uordblks : 0;
    HeapSample("pool-before",-1,false);
    ClearPackedRoomPrefetch();
    HeapSample("pool-after",-1,false);
    poolZoneReserved = false;
    if (trace) {
      const auto heap = mallinfo();
      TraceRoom("SSPS2 POOL RELEASE: reclaimed=%ld B free=%u top=%u",
                static_cast<long>(heapBefore) - static_cast<long>(heap.uordblks), heap.fordblks, heap.keepcost);
    }
  }

  void PrefetchPool(bool synchronous)
  {
    if (!poolPrefetchStarted) {
      poolPrefetchStarted = true;
      poolZoneReserved = true;
      poolAsync = !synchronous;
      const auto start = _pTimer->GetHighPrecisionTimer();
      poolStartedAt = start;
      if (synchronous) {
        poolZoneBytes = PrefetchPackedRoomZone();
      } else if (!StartAsyncPackedRoomZone()) {
        TraceRoom("SSPS2 PREFETCH: could not start disc prefetch");
      }
      poolZoneMicroseconds = Microseconds((_pTimer->GetHighPrecisionTimer() - start).GetSeconds());
    }
    ServicePool();
  }

  void ServicePool()
  {
    if (!poolAsync || !poolZoneReserved) return;
    const auto start = _pTimer->GetHighPrecisionTimer();
    PollAsyncPackedRoomZone();
    poolZoneMicroseconds = std::max(poolZoneMicroseconds,
        Microseconds((_pTimer->GetHighPrecisionTimer() - start).GetSeconds()));
    poolZoneBytes = std::max(poolZoneBytes, ReadyPackedRoomZoneBytes());
  }

  void MarkPoolDoor()
  {
    if (poolDoorSeen) return;
    poolDoorSeen = true;
    poolDoorBytes = ReadyPackedRoomZoneBytes();
    if (poolPrefetchStarted) {
      poolDoorLeadUs = Microseconds((_pTimer->GetHighPrecisionTimer() - poolStartedAt).GetSeconds());
    }
  }

  void TracePoolPrefetch() const
  {
    TraceRoom("SSPS2 PREFETCH: %s %u bytes, %u at door, longest service %u us, lead %u us",
              poolAsync ? "async" : "sync", poolZoneBytes, poolDoorBytes,
              poolZoneMicroseconds, poolDoorLeadUs);
  }

  void SetSector(CBrushSector* sector)
  {
    current = sector;
    // The camera can briefly leave all zoning brushes at a boundary.
    // Reuse the loaded region when it returns to the same sector.
    if (!sector || sector == loadedSector) return;
    dmaKit_wait_fast();
    if (poolZoneReserved && !poolPrefetchStarted &&
        (sector->bsc_iInWorld == 21 || sector->bsc_iInWorld == 13)) {
      TrimPackedRoomZone();
    }
    scene.models.clear();
    brushes.Reset();
    CEntity* const owner = sector->bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
    if (!owner) throw "engine brush sector has no owner";
    RoomBrushTransform transform{owner->GetPlacement().pl_PositionVector, owner->GetRotationMatrix()};
    LoadRoomRegion(graphics.get(), owner->GetWorld()->wo_baBrushes, transform,
                   sector->bsc_iInWorld, usePortals, scene, EngineTextureName, usePortals);
    loadedSector = sector;
  }

  unsigned Project(const CameraTransform& camera, CEntity* viewer,
                   unsigned& throughPortal, unsigned& background, unsigned& modelTriangles,
                   unsigned& brushTriangles, CEntity* priorityActor = nullptr)
  {
    throughPortal = 0;
    background = 0;
    modelTriangles = 0;
    brushTriangles = 0;
#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
    const bool capture = !priorityActor && current && current->bsc_iInWorld == 54
      && stricmp(worldName, "Levels/01_Hatshepsut.wld") == 0;
    if (capture) BeginCourtyardCapture(graphics->Width * 0.5f / camera.focal,
                                       graphics->Height * 0.5f / camera.focal);
#endif
    if (!scene.background.empty()) {
      const auto& rotation = backgroundViewer->GetRotationMatrix();
      const CameraTransform sky{backgroundViewer->GetPlacement().pl_PositionVector,
                                camera.right * rotation, camera.up * rotation,
                                camera.forward * rotation, camera.focal};
      for (auto& mesh : scene.background) {
        background += ProjectRoom(graphics.get(), sky, mesh.surfaces, nullptr, 0,
                                  RoomDepth::Background, 0.12f, RoomOutput::Immediate);
      }
    }
    if (!current) return 0;
    const unsigned triangles = ProjectRoomRegion(graphics.get(), camera,
        current->bsc_iInWorld, scene, throughPortal,
        usePortals ? RoomOutput::Immediate : RoomOutput::Cached);
    if (usePortals) {
      brushTriangles = brushes.Project(*current, camera, EngineTextureName, scene.visibleSectors);
#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
      if (capture) EndCourtyardCapture();
#endif
      modelTriangles = models.Project(graphics.get(), camera, *current, viewer, scene, priorityActor);
    }
    return triangles;
  }

  unsigned ProjectParticles(CWorld& world, CEntity& viewer, CEntity& player, const CPlacement3D& view, float focal)
  {
    return particles.Draw(world, viewer, player, view, focal, scene.visibleSectors, backgroundViewer);
  }

  void ProjectSkyFlares(CWorld& world, CEntity& viewer, const CameraTransform& camera)
  {
    if (skyFlares.empty() || !backgroundViewer) return;
    auto* gs = graphics.get();
    const auto& rotation = backgroundViewer->GetRotationMatrix();
    const auto skyEye = backgroundViewer->GetPlacement().pl_PositionVector;
    const CameraTransform sky{skyEye, camera.right * rotation, camera.up * rotation,
                              camera.forward * rotation, camera.focal};
    const float centerX = gs->Width * 0.5f;
    const float centerY = gs->Height * 0.5f;
    const TIME now = _pTimer->GetLerpedCurrentTick();
    unsigned drawn = 0;
    for (auto& flare : skyFlares) {
      CEntity* entity = flare.entity;
      if (entity->en_ulFlags & (ENF_DELETED | ENF_HIDDEN)) continue;
      const auto* light = entity->GetLightSource();
      if (!light || !light->ls_plftLensFlare) continue;
      const FLOAT3D source = entity->GetLerpedPlacement().pl_PositionVector;
      const auto point = sky.ToCamera(source - sky.eye);
      const float distance = point(3);
      const float dt = Clamp(now - flare.lastUpdate, 0.0f, 0.1f);
      flare.lastUpdate = now;
      if (distance <= 0.12f) {
        flare.opacity = 0.0f;
        continue;
      }
      const float dx = point(1) * sky.focal / distance;
      const float dy = -point(2) * sky.focal / distance;
      if (fabsf(dx) > centerX || fabsf(dy) > centerY) {
        flare.opacity = 0.0f;
        flare.nextVisibilityCheck = now;
        continue;
      }
      if (now >= flare.nextVisibilityCheck) {
        // Check the light in sky space and the corresponding sightline
        // through the playable brushes without reading GS depth back to EE.
        CCastRay skyRay(backgroundViewer, sky.eye, source);
        skyRay.cr_ttHitModels = CCastRay::TT_NONE;
        skyRay.cr_bHitTranslucentPortals = FALSE;
        skyRay.Cast(&world);
        const auto viewDirection = (camera.forward * distance + camera.right * point(1)
                                  + camera.up * point(2)).Normalize();
        CCastRay viewRay(&viewer, camera.eye, camera.eye + viewDirection * 2048.0f);
        viewRay.cr_ttHitModels = CCastRay::TT_NONE;
        viewRay.cr_bHitTranslucentPortals = FALSE;
        viewRay.Cast(&world);
        flare.visible = !skyRay.cr_penHit && !viewRay.cr_penHit;
        flare.nextVisibilityCheck = now + 0.1f;
      }
      flare.opacity = Clamp(flare.opacity + dt * (flare.visible ? 5.0f : -10.0f), 0.0f, 1.0f);
      if (flare.opacity < 0.01f) continue;
      const float centerFade = Max(0.0f, 1.0f - sqrtf(dx * dx + dy * dy) / centerX);
      UBYTE red, green, blue;
      light->GetLightColor(red, green, blue);
      const float luminance = (static_cast<float>(red) + green + blue) / 3.0f;
      const auto& reflections = light->ls_plftLensFlare->lft_aolfFlares;
      for (INDEX i = 0; i < reflections.Count(); ++i) {
        const auto& element = reflections[i];
        const float falloff = light->ls_rFallOff * element.oft_fFallOffFactor;
        const float hotspot = light->ls_rHotSpot * element.oft_fFallOffFactor;
        if (distance >= falloff) continue;
        float fade = flare.opacity;
        if (distance > hotspot) fade *= (falloff - distance) / (falloff - hotspot);
        if (element.olf_ulFlags & OLF_FADEOFCENTER) fade *= centerFade;
        const float size = gs->Width * (element.olf_ulFlags & OLF_FADESIZE ? fade : 1.0f);
        const float intensity = element.olf_fLightAmplification
            * (element.olf_ulFlags & OLF_FADEINTENSITY ? fade : flare.opacity);
        const float width = element.olf_fSizeIOverScreenSizeI * size;
        const float height = element.olf_fSizeJOverScreenSizeI * size;
        if (intensity < 0.01f || width < 2.0f || height < 2.0f) continue;
        if (!drawn) {
          EnsureRoomQueueSpace(gs, 0);
          gsKit_set_test(gs, GS_ZTEST_OFF);
          gsKit_set_clamp(gs, GS_CMODE_CLAMP);
          gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 2, 1, 0x80), GS_SETTING_OFF);
          gs->PrimAlphaEnable = GS_SETTING_ON;
        }
        auto* material = FindOrDecodeTexture(element.olf_toTexture.GetName(), scene.materials, true);
        BindRoomTexture(gs, *material);
        const auto channel = [&](UBYTE value) {
          return static_cast<unsigned>(Clamp(Lerp(static_cast<float>(value), luminance,
                                            element.olf_fLightDesaturation) * intensity * 0.5f, 0.0f, 128.0f));
        };
        const float offset = 1.0f - element.olf_fReflectionPosition;
        DrawFlareQuad(gs, material->texture, centerX + dx * offset, centerY + dy * offset,
                      width, height, element.olf_aRotationFactor * dx / gs->Width,
                      color_to_RGBAQ(channel(red), channel(green), channel(blue), 0x80, 1.0f));
        ++drawn;
      }
    }
    if (!drawn) return;
    gs->PrimAlphaEnable = GS_SETTING_OFF;
    gsKit_set_clamp(gs, GS_CMODE_REPEAT);
    gsKit_set_test(gs, GS_ZTEST_ON);
    if (!tracedSkyFlare) {
      TraceRoom("SSPS2 SKY: rendered %u authored flare sprites", drawn);
      tracedSkyFlare = true;
    }
  }

  double TakeModelTransformSeconds() { return models.TakeTransformSeconds(); }

  unsigned ProjectViewModel(CPlayer& player)
  {
    const auto previousWeapon = activeWeapon;
    const auto reads = RoomTexturePackReads();
    const auto decodes = RoomTextureDecodes();
    const auto start = _pTimer->GetHighPrecisionTimer();
    const auto triangles = models.ProjectViewModel(graphics.get(), player, viewModel, activeWeapon);
    if (previousWeapon != activeWeapon) {
      auto elapsed = _pTimer->GetHighPrecisionTimer() - start;
      TraceRoom("SSPS2 WEAPON SWITCH: %ld to %ld, %s, %u us, %u packed reads, %u decodes, %u materials",
                static_cast<long>(previousWeapon), static_cast<long>(activeWeapon),
                ps2KeepViewModelTextures ? "retain" : "clear",
                static_cast<unsigned>(elapsed.GetSeconds() * 1000000.0),
                RoomTexturePackReads() - reads, RoomTextureDecodes() - decodes,
                static_cast<unsigned>(viewModel.materials.size()));
    }
    return triangles;
  }

  void BeginFrame(COLOR color)
  {
    UBYTE red, green, blue;
    ColorToRGB(color, red, green, blue);
    gsKit_clear(graphics.get(), GS_SETREG_RGBAQ(red, green, blue, 0x80, 0));
  }

  void Present(COLOR color)
  {
    BeginFrame(color);
    DrawMeshes(graphics.get(), scene.meshes);
    EndFrame();
  }

  // Time spent waiting for vertical blank since the last call. Frame time
  // minus this is the time the frame actually needed.
  double TakeVsyncWait()
  {
    const double seconds = vsyncWaitSeconds;
    vsyncWaitSeconds = 0;
    return seconds;
  }

  unsigned EndFrame(const RuntimeHudView* hudView = nullptr, HitchFrame* hitch = nullptr)
  {
    GSGLOBAL* const gs = graphics.get();
    EnsureRoomQueueSpace(gs, 0);
    const unsigned hudTriangles = hudView ? hud.Draw(*hudView) : 0;
    EnsureRoomQueueSpace(gs, 0);
    const auto submitStart = _pTimer->GetHighPrecisionTimer();
    if (hitch) hitch->beforeSubmit = ReadGraphicsStatus();
    GuardStage("submit",128);
    gsKit_queue_exec(gs);
    const auto waitStart = _pTimer->GetHighPrecisionTimer();
    if (hitch) hitch->afterSubmit = ReadGraphicsStatus();
    GuardStage("flip",256);
    gsKit_sync_flip(gs);
    GuardPresented();
    const auto flip = (_pTimer->GetHighPrecisionTimer() - waitStart).GetSeconds();
    vsyncWaitSeconds += flip;
    if (hitch) {
      hitch->submit = (waitStart - submitStart).GetSeconds();
      hitch->flip = flip;
    }
    if (usePortals) {
      ReleaseUploadedRoomTextures(scene);
      particles.TrimTextures();
      brushes.TrimTextures();
      ReleaseUploadedRoomTextures(viewModel.materials, 96 * 1024);
      hud.TrimTextures();
    }
    gsKit_TexManager_nextFrame(gs);
    return hudTriangles;
  }

private:
  bool poolPrefetchStarted = false;
  bool poolZoneReserved = false;
  bool poolDoorSeen = false;
  bool poolAsync = false;
  unsigned poolZoneBytes = 0;
  unsigned poolDoorBytes = 0;
  unsigned poolDoorLeadUs = 0;
  CTimerValue poolStartedAt{};
  unsigned poolZoneMicroseconds = 0;

  void ClearViewModel()
  {
    if (!viewModel.materials.empty()) dmaKit_wait_fast();
    for (const auto& material : viewModel.materials) {
      gsKit_TexManager_free(graphics.get(), &material->texture);
    }
    viewModel.models.clear();
    viewModel.materials.clear();
    activeWeapon = -1;
  }

  void ClearSector()
  {
    if (!scene.materials.empty()) {
      dmaKit_wait_fast();
      for (const auto& material : scene.materials) {
        gsKit_TexManager_free(graphics.get(), &material->texture);
      }
    }
    brushes.Reset();
    particles.Reset();
    scene.visibleSectors.clear();
    scene.meshes.clear();
    scene.background.clear();
    scene.models.clear();
    scene.materials.clear();
    scene.portals.clear();
    loadedSector = nullptr;
  }

  // The live renderer uses the one-shot queue and flushes it before large
  // packets. Keep the unused persistent queue small to leave EE heap room.
  RoomGraphics graphics = InitRoomGraphics(128 * 1024, 16 * 1024);
  bool usePortals;
  double vsyncWaitSeconds = 0;
  CTFileName worldName;
  CEntity* backgroundViewer = nullptr;
  CBrushSector* current = nullptr;
  CBrushSector* loadedSector = nullptr;
  std::vector<SkyFlare> skyFlares;
  bool tracedSkyFlare = false;
  RoomScene scene;
  RoomScene viewModel;
  INDEX activeWeapon = -1;
  RuntimeModels models;
  RuntimeHud hud{graphics.get()};
  RuntimeParticles particles{graphics.get()};
  RuntimeBrushes brushes{graphics.get()};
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

  RuntimeSectorRenderer renderer(false);
  renderer.SetSector(sectors[sectorIndex]);
  unsigned throughPortal, background, modelTriangles, brushTriangles;
  const unsigned triangles = renderer.Project(MakeRoomCamera(renderer.Graphics(), eye, heading, pitch),
                                              nullptr, throughPortal, background,
                                              modelTriangles, brushTriangles);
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

extern void CPlayerWeapons_Precache(ULONG available);

static void PreloadHatshepsutAssets(const CWorld& world)
{
  if (stricmp(world.wo_fnmFileName, "Levels/01_Hatshepsut.wld") != 0) return;
  // Use the engine component cache without granting inventory.
  const auto before = mallinfo().uordblks;
  CPlayerWeapons_Precache((1ul << 3) | (1ul << 4));
  TraceRoom("SSPS2 SHOTGUN CACHE: models and textures delta=%ld B",
            static_cast<long>(mallinfo().uordblks) - static_cast<long>(before));
  // This list covers the opening courtyard. PCM stays in the standard cache,
  // where the next level and low-memory recovery can release it.
  constexpr const char* openingSounds[] = {
    "Models/Weapons/SingleShotgun/Sounds/_Fire.wav",
    "Models/Weapons/DoubleShotgun/Sounds/Fire.wav",
    "Models/Weapons/DoubleShotgun/Sounds/Reload.wav",
    "Sounds/Environment/rain.wav",
    "Sounds/Environment/wind.wav",
    "Sounds/Environment/Thunders/Thunder1.wav",
    "Sounds/Environment/Thunders/Thunder2.wav",
    "Sounds/Environment/Thunders/Thunder3.wav",
    "Sounds/Player/Quotes/ready_for_battle.wav",
    "Sounds/Misc/Silence.wav",
    "Sounds/Weapons/_BulletHitWall.wav",
    "Models/Weapons/Colt/Sounds/Fire.wav",
    "Sounds/Player/WalkR.wav",
    "Sounds/Player/WalkL.wav",
    "Models/Weapons/Colt/Sounds/Reload.wav",
    "Sounds/Misc/Teleport.wav",
    "Models/Enemies/Headman/Sounds/Sight.wav",
    "Models/Enemies/Headman/Sounds/FireRocketman.wav",
    "Sounds/Player/WoundMedium.wav",
    "Models/Enemies/Headman/Sounds/Wound.wav",
    "Models/Enemies/Headman/Sounds/Death.wav",
    "Sounds/Player/Info.wav",
    "Sounds/Items/HealthSmall.wav",
  };
  const auto load = [](const char* path, bool optional = false) {
    bool loaded = false;
    try {
      auto* sound = _pSoundStock->Obtain_t(CTFileName(CTString(path)));
      loaded = sound->LoadPS2PCM(optional);
      _pSoundStock->Release(sound);
    } catch (const char* error) {
      TraceRoom("SSPS2 PREWARM: %s: %s", path, error);
    }
    return loaded;
  };
  unsigned loaded = 0;
  for (const auto* path : openingSounds) loaded += load(path);
  TraceRoom("SSPS2 PREWARM: %u/%u opening sounds ready", loaded,
            static_cast<unsigned>(sizeof(openingSounds) / sizeof(openingSounds[0])));
  const long beforeExtra = CSoundData::CachedPS2PCMBytes();
  TraceRoom("SSPS2 AUDIO: cap=%u opening_pcm=%ld B", ps2LimitEffects ? PS2VoiceBudget::Limit : 0u, beforeExtra);
  if (!ps2CombatAudio) return;
  constexpr const char* extraSounds[] = {
    "Models/Enemies/Eyeman/Sounds/Sight.wav",
    "Models/Enemies/Eyeman/Sounds/Punch.wav",
    "Models/Enemies/Eyeman/Sounds/Idle.wav",
    "Sounds/Player/WoundWeak.wav",
    "Sounds/Items/Weapon.wav",
    "Sounds/Player/Jump.wav",
    "Sounds/Player/Land.wav",
    "Models/Enemies/Eyeman/Sounds/Mumble.wav",
  };
  loaded = 0;
  for (const auto* path : extraSounds) loaded += load(path, true);
  const long after = CSoundData::CachedPS2PCMBytes();
  TraceRoom("SSPS2 PREWARM: %u/%u extra sounds ready, added=%ld B cached=%ld B",
            loaded, static_cast<unsigned>(sizeof(extraSounds) / sizeof(extraSounds[0])), after - beforeExtra, after);
}

static bool IsDarkAmbient(COLOR ambient)
{
  // Engine colors are RRGGBBAA. Ignore the low alpha byte.
  return (ambient & 0xe0e0e000u) == 0;
}

static bool TempleInterior(INDEX sector)
{
  switch (sector) {
    case 7: case 9: case 13: case 17: case 21: case 24:
    case 33: case 36: case 39: case 53: return true;
    default: return false;
  }
}

bool PlayLoadedSession(CGame& game)
{
  bool startPressed = false;
  unsigned peakTicks = 0, sessionPeak = 0, sessionTicks = 0;
  ps2TimerTicksDropped = ps2ServerTicksDropped = ps2ServerCappedFrames = ps2DeferredFrames = 0;
  ps2RejectSweepsOutsidePolygonPlane = ps2UseFloatCollisionSqrt = ps2CombatPacing;
  TraceRoom("SSPS2 PACING: local_cap=%u plane=%u sqrtf=%u", ps2CombatPacing ? 2u : 0u,
            unsigned(ps2RejectSweepsOutsidePolygonPlane), unsigned(ps2UseFloatCollisionSqrt));
  SE_LoadDefaultFonts();
  _pInput->EnableInput(static_cast<HWND>(nullptr));
  if (!PS2PadPortOpen(0)) throw "could not open PS2 pad port 1";
  const bool hw = _pSound->IsActive() && PS2BankStart(_fnmApplicationPath);
  TraceRoom("SSPS2 SOUND MODE: %s", hw ? "SPU2" : ps2RequestSpu ? "PCM FALLBACK" : "PCM");
  scr_printf("  Audio active: %s\n", hw ? "SPU2 ADPCM" : ps2RequestSpu ? "PCM FALLBACK" : "PCM");
  ps2LimitEffects = ps2CombatAudio;
  ps2PeakEffects = ps2SkippedEffects = ps2LimitedMixes = 0;
  PreloadHatshepsutAssets(_pNetwork->ga_World);
  scr_printf("  6/6  Starting graphics...\n");
  RuntimeSectorRenderer renderer(true);
  GSGLOBAL* const gs = renderer.Graphics();
  const auto focal = MakeRoomCamera(gs, FLOAT3D(0, 0, 0), 0, 0).focal;
  unsigned frames = 0;
  unsigned portalFrames = 0;
  unsigned backgroundFrames = 0;
  unsigned particleFrames = 0;
  unsigned modelFrames = 0;
  unsigned brushFrames = 0;
  unsigned viewModelFrames = 0;
  unsigned hudFrames = 0;
  unsigned timerPeak = 0, timerReports = 0, slowTimers = 0;
  unsigned reloads = 0;
  CTimerValue fpsStart = _pTimer->GetHighPrecisionTimer();
  unsigned fpsFrames = 0, particleTrianglesPerWindow = 0;
  unsigned decodesAtWindowStart = RoomTextureDecodes();
  unsigned packReadsAtWindowStart = RoomTexturePackReads();
  double roomSeconds = 0, particleSeconds = 0, gameSeconds = 0, soundSeconds = 0;
  double tickHandlerSeconds = 0;
  unsigned fps = 0;
  CTimerValue lastFrame = fpsStart;
  unsigned worstFrameMs = 0;
  unsigned worstFrameMsShown = 0;
  double vsyncWait = 0;
  unsigned busyMs = 0;
  unsigned statsSeconds = 0;
  // Ignore a held VU1 startup modifier until the first release.
  bool upHeld = false, downHeld = ps2RoomVu1, leftHeld = false, rightHeld = false;
  long health = 0;
  long kills = 0;
  INDEX previousSector = -1;
  unsigned chamberFrames = 0, chamberReads = 0, chamberDecodes = 0;
  CPlacement3D lastView;
  if (!game.gm_lpLocalPlayers[0].lp_pplsPlayerSource) throw "the game has no local player input source";
  const auto effectsLabel = [] { return ps2ReducedParticles ? "FX LITE" : "FX FULL"; };
  ps2ReducedParticles = true;
  TraceRoom("SSPS2 FX: %s (D-pad left for Full, right for Lite)", effectsLabel());
  TraceRoom("SSPS2 PLAY: input ready");
  const bool profileHatshepsut = stricmp(_pNetwork->ga_World.wo_fnmFileName, "Levels/01_Hatshepsut.wld") == 0;
  HitchFrame worstHitches[4]{};
  // Keep recent timings as numbers. Format the sample history only when
  // saving a slowdown or leaving the session.
  struct FrameSample {
    unsigned frame, ms, ticks, game, mover, clip, sound, load, room, effects, reads, decodes;
    long sector;
  };
  constexpr unsigned historySize = 8;
  FrameSample history[historySize]{};
  unsigned samples = 0, slowdownEvents = 0;
  const auto sessionStart = fpsStart;
  SlowFrameGate slowFrames;
  const auto dumpHistory = [&](const char* reason) {
    TraceRoom("SSPS2 HISTORY: reason=%s samples=%u events=%u", reason, std::min(samples, historySize), slowdownEvents);
    for (unsigned i = samples - std::min(samples, historySize); i < samples; ++i) {
      const auto& f = history[i % historySize];
      TraceRoom("SSPS2 FRAME: frame=%u sector=%ld ms=%u ticks=%u us game=%u mover=%u clip=%u sound=%u load=%u room=%u effects=%u reads=%u decodes=%u",
                f.frame, f.sector, f.ms, f.ticks, f.game, f.mover, f.clip, f.sound, f.load,
                f.room, f.effects, f.reads, f.decodes);
    }
  };
  bool poolPrefetchEnabled = false;
  bool poolPrefetchSync = false;
  bool tracedSector33 = false;
  unsigned approachWorstUs = 0;
  unsigned lastGameHitchFrame = 0;
  unsigned worstLoggedGameUs = 0;
  unsigned suppressedGameHitches = 0;
  unsigned suppressedGamePeakUs = 0;
  bool savedSector17 = false;
  bool savedSector33 = false;
  INDEX entityTraceSector = -1;
  ULONG tracedEntityIds[24]{};
  unsigned tracedEntityCount = 0;
  const auto traceEntity = [&](ULONG id, const char* role, unsigned elapsedUs) {
    auto* const end = tracedEntityIds + tracedEntityCount;
    if (!id || tracedEntityCount == sizeof(tracedEntityIds) / sizeof(tracedEntityIds[0])
        || std::find(tracedEntityIds, end, id) != end) return;
    tracedEntityIds[tracedEntityCount++] = id;
    // An event can delete its source. Resolve the ID after the loop without
    // using EntityFromID, which asserts when an entity is absent.
    FOREACHINDYNAMICCONTAINER(_pNetwork->ga_World.wo_cenAllEntities, CEntity, candidate) {
      if (candidate->en_ulID != id || (candidate->en_ulFlags & ENF_DELETED)) continue;
      const auto* entityClass = candidate->en_pecClass;
      const char* className = entityClass && entityClass->ec_pdecDLLClass
          ? entityClass->ec_pdecDLLClass->dec_strName : "?";
      TraceRoom("SSPS2 ENTITY ID: sector=%ld role=%s id=%lu class=%.50s name=\"%.70s\" cost_us=%u",
                static_cast<long>(previousSector), role, static_cast<unsigned long>(id), className,
                static_cast<const char*>(candidate->GetName()), elapsedUs);
      return;
    }
    TraceRoom("SSPS2 ENTITY ID: sector=%ld role=%s id=%lu status=not_live cost_us=%u",
              static_cast<long>(previousSector), role, static_cast<unsigned long>(id), elapsedUs);
    // A watched entity that has not spawned can still be identified later.
    if (elapsedUs == 0) --tracedEntityCount;
  };
  const auto traceSuppressed = [&] {
    const unsigned reuploads = TakeSuppressedTextureReuploads();
    const unsigned recoveries = TakeTextureRecoveries();
    if (suppressedGameHitches || reuploads || recoveries) {
      TraceRoom("SSPS2 TRACE COUNTS: frame=%u game_hitches=%u game_peak_us=%u texture_reuploads=%u texture_recoveries=%u",
                frames, suppressedGameHitches, suppressedGamePeakUs, reuploads, recoveries);
    }
    suppressedGameHitches = 0;
    suppressedGamePeakUs = 0;
  };
  if (profileHatshepsut) renderer.ReservePool();
  ps2BrushProjections = 0;
  ps2BrushProjectionReuses = 0;
  ps2BrushPolygonSweeps = 0;
  ps2BrushPlaneRejectCandidates = 0;
  ps2AuthoritativeTicks = 0;
  ps2PredictedTicks = 0;
  constexpr const char* sections[] = {"courtyard", "doorway", "pool", "final chamber"};

  bool finished=false, dead=false;
  unsigned lastSave=0;
  HeapStart(RoomDiagnosticsEnabled());
  HeapSample("start",-1,false);
  const auto preserve=[&](const char* reason) {
    if (!RoomDiagnosticsEnabled()) return;
    TraceRoom("SSPS2 RUN: %s frames=%u health=%ld kills=%ld",reason,frames,health,kills);
    PS2MusicStats();
    PS2BankReport();
    HeapSample(reason,previousSector,true);
    PreserveRun(reason);
    lastSave=frames;
  };
  while (game.gm_bGameOn) {
    // Sample even when this frame is too early to run a game tick.
    _pInput->GetInput(TRUE);
    // TimerLoop can call ServerLoop multiple times before one render.
    ps2FrameTicks = 0;
    ps2CapServerFrame = ps2CombatPacing && !_pNetwork->IsNetworkEnabled() && !_pNetwork->ga_bDemoPlay;
    struct EndFrameBudget {
      ~EndFrameBudget() { ps2CapServerFrame = false; }
    } endFrameBudget;
    ps2ServerActionsThisFrame = 0;
    ps2ServerFrameAlreadyCapped = false;
    const auto tickStart = _pTimer->GetHighPrecisionTimer();
    const auto startMover = ps2MoverTime;
    const auto startClip = ps2WorldClipTime;
    const unsigned startClips = ps2WorldClipCalls;
    const unsigned startReads = RoomTexturePackReads();
    const unsigned startDecodes = RoomTextureDecodes();
    const bool tickPending = PS2UsbPending();
    ps2TickCosts = {};
    ps2InsideTick = true;
    _pTimer->HandleTimerHandlers();
    ps2InsideTick = false;
    const double tickSeconds = (_pTimer->GetHighPrecisionTimer() - tickStart).GetSeconds();
    tickHandlerSeconds += tickSeconds;
    // Keep the first few stalls plus records. Avoid triggering USB writes
    // from unbounded diagnostic lines during sustained low frame rates.
    if (tickSeconds >= 0.050) ++slowTimers;
    if (RoomDiagnosticsEnabled() && tickSeconds >= 0.050 &&
        (timerReports < 4 || Microseconds(tickSeconds) > timerPeak || (tickPending && timerReports < 12))) {
      timerPeak = std::max(timerPeak, Microseconds(tickSeconds));
      ++timerReports;
      const auto& c = ps2TickCosts;
      TraceRoom("SSPS2 TIMER: frame=%u prev_sector=%ld us=%u usb_pending=%u network=%u mixer=%u calls=%u available=%u write=%u voices=%u decode=%u read=%u",
                frames+1, long(previousSector), Microseconds(tickSeconds), unsigned(tickPending),
                c.network, c.mixer, c.calls, c.available, c.write, c.voices, c.decode, c.read);
    }
    if (RoomDiagnosticsEnabled()) timerPeak=std::max(timerPeak,Microseconds(tickSeconds));
    bool loadCheckpoint = _pShell->GetINDEX("gam_bQuickLoad") != 0;
    bool restarted = false;
    if (loadCheckpoint) ps2CapServerFrame = false;
    if (loadCheckpoint && !FileExists(game.GetQuickSaveName(FALSE))) {
      _pShell->SetINDEX("gam_bQuickLoad", 0);
      loadCheckpoint = false;
      auto* input = game.gm_lpLocalPlayers[0].lp_pplsPlayerSource;
      auto* player = input ? static_cast<CPlayer*>(_pNetwork->GetLocalPlayerEntity(input)) : nullptr;
      if (player && player->GetHealth() <= 0) {
        const CTFileName world = _pNetwork->ga_World.wo_fnmFileName;
        CUniversalSessionProperties properties;
        std::memcpy(properties.usp_aubDummy, _pNetwork->GetSessionProperties(),
                    sizeof(properties.usp_aubDummy));
        preserve("restart");
        renderer.ResetWorld();
        previousSector = -1;
        TraceRoom("SSPS2 PLAY: restarting level after death without a checkpoint");
        if (!game.NewGame(world, world, properties.usp_sp)) throw "could not restart the local game";
        PreloadHatshepsutAssets(_pNetwork->ga_World);
        restarted = true;
      } else {
        TraceRoom("SSPS2 PLAY: no checkpoint available");
      }
    }
    if (loadCheckpoint) {
      preserve("checkpoint");
      renderer.ResetWorld();
      previousSector = -1;
      TraceRoom("SSPS2 PLAY: loading checkpoint");
    }
    bool sampleHeap=false;
    const bool diagnostics = RoomDiagnosticsEnabled();
    const bool fullTrace = RoomDiagnosticsVerbose();
    PS2GameLoopTiming gameTiming{};
    const CTimerValue gameMoverStart = ps2MoverTime;
    const CTimerValue gameClipStart = ps2WorldClipTime;
    const unsigned ticksBeforeGame = ps2AuthoritativeTicks;
    const CTimerValue gameStart = _pTimer->GetHighPrecisionTimer();
    {
      struct ClearGameTiming {
        ~ClearGameTiming() { ps2GameLoopTiming = nullptr; }
      } clearGameTiming;
      if (diagnostics) ps2GameLoopTiming = &gameTiming;
      game.GameMainLoop();
    }
    peakTicks = std::max(peakTicks, ps2FrameTicks);
    sessionPeak = std::max(sessionPeak, ps2FrameTicks);
    sessionTicks += ps2FrameTicks;
    const CTimerValue gameEnd = _pTimer->GetHighPrecisionTimer();
    const auto totalGameUs = Microseconds((gameEnd - gameStart).GetSeconds());
    constexpr ULONG WatchedEntity = 1458;
    const unsigned entityTraceThresholdUs = fullTrace ? 5000 : 50000;
    const unsigned gameHitchThresholdUs = fullTrace ? ps2GameHitchThresholdUs : 250000;
    const auto us = [](CTimerValue timing) { return Microseconds(timing.GetSeconds()); };
    if (diagnostics && previousSector >= 0) {
      const bool enteringSector = entityTraceSector != previousSector;
      if (enteringSector) {
        entityTraceSector = previousSector;
        tracedEntityCount = 0;
      }
      if (totalGameUs >= gameHitchThresholdUs) {
        const unsigned eventUs = us(gameTiming.topEvent);
        const unsigned moverUs = us(gameTiming.topMover);
        if (eventUs >= entityTraceThresholdUs || gameTiming.eventId == WatchedEntity) {
          traceEntity(gameTiming.eventId, "event", eventUs);
        }
        if (moverUs >= entityTraceThresholdUs || gameTiming.moverId == WatchedEntity) {
          traceEntity(gameTiming.moverId, "mover", moverUs);
        }
      }
      if (enteringSector && (previousSector == 21 || previousSector == 54))
        traceEntity(WatchedEntity, "watch", 0);
      if (gameTiming.moverId && us(gameTiming.topMover) >= 8000)
        traceEntity(gameTiming.moverId, "mover", us(gameTiming.topMover));
    }
    if (diagnostics && totalGameUs >= gameHitchThresholdUs) {
      constexpr unsigned CooldownFrames = 30;
      constexpr unsigned RecordMarginUs = 25000;
      const bool newRecord = totalGameUs > worstLoggedGameUs
          && totalGameUs - worstLoggedGameUs >= RecordMarginUs;
      if (!worstLoggedGameUs || newRecord || frames - lastGameHitchFrame >= CooldownFrames) {
        worstLoggedGameUs = std::max(worstLoggedGameUs, totalGameUs);
        lastGameHitchFrame = frames;
        TraceRoom("SSPS2 GAME HITCH: frame=%u sector_before=%ld ticks=%u total=%u us net=%u recv=%u stream=%u predict=%u",
                  frames, static_cast<long>(previousSector), ps2AuthoritativeTicks - ticksBeforeGame,
                  totalGameUs, us(gameTiming.network), us(gameTiming.receive), us(gameTiming.stream),
                  us(gameTiming.prediction));
        TraceRoom("SSPS2 GAME PHASES: frame=%u us actions=%u timers=%u movers=%u movers_all=%u clip=%u world=%u sync=%u script=%u top_event=%lu:%u top_mover=%lu:%u",
                  frames, us(gameTiming.actions), us(gameTiming.timers), us(gameTiming.movers),
                  us(ps2MoverTime - gameMoverStart), us(ps2WorldClipTime - gameClipStart),
                  us(gameTiming.world), us(gameTiming.sync), us(gameTiming.script),
                  static_cast<unsigned long>(gameTiming.eventId), us(gameTiming.topEvent),
                  static_cast<unsigned long>(gameTiming.moverId), us(gameTiming.topMover));
      } else {
        ++suppressedGameHitches;
        suppressedGamePeakUs = std::max(suppressedGamePeakUs, totalGameUs);
      }
    }
    auto mover = ps2MoverTime - startMover;
    auto clip = ps2WorldClipTime - startClip;
    const unsigned clips = ps2WorldClipCalls - startClips;
    if (loadCheckpoint) {
      if (!game.gm_bGameOn) throw "could not load the checkpoint";
      ++reloads;
      TraceRoom("SSPS2 PLAY: checkpoint loaded");
    }
    if (_pInput->GetButtonState(FIRST_JOYBUTTON + PS2Start)) {
      startPressed = true;
      TraceRoom("SSPS2 EXIT: Start pressed at frame %u", frames);
      break;
    }
    // D-pad up and down step through the texture-coordinate hardware diagnostic.
    const bool up = _pInput->GetButtonState(FIRST_JOYBUTTON + PS2Up) != 0;
    const bool down = _pInput->GetButtonState(FIRST_JOYBUTTON + PS2Down) != 0;
    if (up && !upHeld) CycleUvMode(1);
    if (down && !downHeld) CycleUvMode(-1);
    const bool left = _pInput->GetButtonState(FIRST_JOYBUTTON + PS2Left) != 0;
    const bool right = _pInput->GetButtonState(FIRST_JOYBUTTON + PS2Right) != 0;
    const bool selectFull = left && !leftHeld;
    const bool selectLite = right && !rightHeld;
    const bool effectsChanged = (selectFull && ps2ReducedParticles)
                             || (selectLite && !selectFull && !ps2ReducedParticles);
    if (effectsChanged) {
      ps2ReducedParticles = !selectFull;
      TraceRoom("SSPS2 FX: %s", effectsLabel());
    }
    leftHeld = left;
    rightHeld = right;
    upHeld = up;
    downHeld = down;
    auto* const input = game.gm_lpLocalPlayers[0].lp_pplsPlayerSource;
    auto* const player = input ? static_cast<CPlayer*>(_pNetwork->GetLocalPlayerEntity(input)) : nullptr;
    if (!player || (frames == 0 && game.GetLivePlayersCount() != 1)) {
      renderer.Present(C_BLACK);
      renderer.TakeVsyncWait();
      continue;
    }

    CPlacement3D view;
    player->GetLerpedAbsoluteViewPlacement(view);
    CEntity* viewer = player->GetViewEntity();
    float viewFocal = focal;
    COLOR cameraFade = 0;
    bool widescreen = false;
    if (player->m_penCamera != nullptr) {
      auto* sceneCamera = static_cast<CCamera*>(player->m_penCamera.ep_pen);
      viewer = sceneCamera;
      view = sceneCamera->GetLerpedPlacement();
      const float fov = Lerp(sceneCamera->m_fLastFOV, sceneCamera->m_fFOV, _pTimer->GetLerpFactor());
      viewFocal = renderer.Graphics()->Width * 0.5f
                / std::tan(Clamp(fov, 1.0f, 160.0f) * 3.14159265f / 360.0f);
      const float ratio = sceneCamera->m_tmDelta > 0.001f
        ? (_pTimer->GetLerpedCurrentTick() - sceneCamera->m_tmAtMarker) / sceneCamera->m_tmDelta : 0;
      cameraFade = LerpColor(sceneCamera->m_colFade0, sceneCamera->m_colFade1, Clamp(ratio, 0.0f, 1.0f));
      widescreen = sceneCamera->m_bWideScreen;
    }
    if (!viewer) viewer = player;
    const CTimerValue soundStart = _pTimer->GetHighPrecisionTimer();
    player->ListenFromEntity(viewer, view);
    _pSound->UpdateSounds();
    _pSound->MixSounds();
    const CTimerValue soundEnd = _pTimer->GetHighPrecisionTimer();

    CWorld& world = *viewer->GetWorld();
    if (world.wo_pecWorldBaseClass && world.wo_pecWorldBaseClass->ec_pdecDLLClass
        && world.wo_pecWorldBaseClass->ec_pdecDLLClass->dec_OnWorldRender) {
      world.wo_pecWorldBaseClass->ec_pdecDLLClass->dec_OnWorldRender(&world);
    }
    const auto sectorStart = _pTimer->GetHighPrecisionTimer();
    const float z = view.pl_PositionVector(3);
    const bool atPoolEntry = profileHatshepsut && z <= -318.0f && z >= -343.0f;
    CapturePoolTextureRequests(atPoolEntry);
    auto* const sector = FindCameraSector(*viewer, view.pl_PositionVector);
    if (diagnostics && !fullTrace && sector) {
      const INDEX sectorId = sector->bsc_iInWorld;
      if ((sectorId == 17 && !savedSector17) || (sectorId == 33 && !savedSector33)) {
        savedSector17 |= sectorId == 17;
        savedSector33 |= sectorId == 33;
        TraceRoom("SSPS2 BREADCRUMB: frame=%u approaching_sector=%ld", frames, static_cast<long>(sectorId));
      }
    }
    const bool corridorApproach = profileHatshepsut && !player->m_penCamera && sector
        && sector->bsc_iInWorld == 9 && !tracedSector33;
    ps2TraceSector33Entry = profileHatshepsut && !player->m_penCamera && sector
        && sector->bsc_iInWorld == 33 && !tracedSector33;
    BeginRoomTextureTiming(atPoolEntry || ps2TraceSector33Entry);
    renderer.SetWorld(world);
    ps2TraceDoorwayPack = profileHatshepsut && sector && sector->bsc_iInWorld == 24;
    renderer.SetSector(sector);
    if (corridorApproach && ps2Sector33Prewarm) ServiceSector33Prewarm();
    if (profileHatshepsut && !poolPrefetchEnabled) {
      const bool manual = _pInput->GetButtonState(FIRST_JOYBUTTON + PS2R3) != 0;
      const bool earlyCorridor = ps2AutoStartPoolPrefetch && !player->m_penCamera
          && sector && sector->bsc_iInWorld == 33 && z > -315.0f;
      if (manual || earlyCorridor) {
        poolPrefetchEnabled = true;
        poolPrefetchSync = manual && _pInput->GetButtonState(FIRST_JOYBUTTON + PS2Right) != 0;
        TraceRoom("SSPS2 PREFETCH: enabled for the pool (%s), source %s at z %.2f",
                  poolPrefetchSync ? "sync" : "async", manual ? "manual" : "sector 33",
                  static_cast<double>(z));
      }
    }
    if (poolPrefetchEnabled) {
      if (sector && sector->bsc_iInWorld == 33 && z > -315.0f) {
        renderer.PrefetchPool(poolPrefetchSync);
      } else {
        renderer.ServicePool();
      }
      if (atPoolEntry) renderer.MarkPoolDoor();
    }
    // The renderer can reserve the zone even when no disc read was started.
    // Free that reservation once the player has cleared the pool corridor.
    if (profileHatshepsut && !player->m_penCamera && z < -381.0f) renderer.ReleasePool();
    const auto sectorEnd = _pTimer->GetHighPrecisionTimer();
    FLOATmatrix3D rotation;
    MakeRotationMatrixFast(rotation, view.pl_OrientationAngle);
    const CameraTransform camera{view.pl_PositionVector, FLOAT3D(1, 0, 0) * rotation,
                                 FLOAT3D(0, 1, 0) * rotation, FLOAT3D(0, 0, -1) * rotation, viewFocal};
    const bool sampleLighting = RoomDiagnosticsEnabled() && sector
        && (sector->bsc_iInWorld != previousSector || effectsChanged);
    const bool unlitTemple = profileHatshepsut && ps2ReducedParticles && sector
        && IsDarkAmbient(sector->bsc_colAmbient) && TempleInterior(sector->bsc_iInWorld);
    BeginRoomFrame(sector ? sector->bsc_iInWorld : -1, sampleLighting, unlitTemple);
    renderer.BeginFrame(world.wo_colBackground);
    unsigned throughPortal, background, modelTriangles, brushTriangles;
    const CTimerValue roomStart = _pTimer->GetHighPrecisionTimer();
    const unsigned triangles = renderer.Project(camera, viewer, throughPortal, background,
                                                modelTriangles, brushTriangles,
                                                player->m_penCamera ? player : nullptr);
    if (sampleLighting && triangles) {
      TraceRoomLighting(sector->bsc_colAmbient, ps2ReducedParticles, renderer.FlareSources());
    }
    if (brushTriangles > 0 && brushFrames++ == 0) {
      TraceRoom("SSPS2 PLAY: first detail brush frame rendered %u triangles", brushTriangles);
    }
    const CTimerValue particleStart = _pTimer->GetHighPrecisionTimer();
    const unsigned particleTriangles = renderer.ProjectParticles(world, *viewer, *player, view, viewFocal);
    if (particleTriangles && particleFrames++ == 0) {
      TraceRoom("SSPS2 PLAY: first world particle frame rendered %u triangles", particleTriangles);
    }
    renderer.ProjectSkyFlares(world, *viewer, camera);
    const CTimerValue particleEnd = _pTimer->GetHighPrecisionTimer();
    const unsigned viewTriangles = renderer.ProjectViewModel(*player);
    const CTimerValue now = _pTimer->GetHighPrecisionTimer();
    const auto frameMs = static_cast<unsigned>((now - lastFrame).GetSeconds() * 1000.0 + 0.5);
    lastFrame = now;
    if (loadCheckpoint || restarted || effectsChanged || player->m_penCamera != nullptr) {
      fpsStart = now;
      fpsFrames = 0;
      particleTrianglesPerWindow = 0;
      fps = 0;
      worstFrameMs = 0;
      vsyncWait = 0;
      roomSeconds = particleSeconds = gameSeconds = soundSeconds = tickHandlerSeconds = 0;
      decodesAtWindowStart = RoomTextureDecodes();
      packReadsAtWindowStart = RoomTexturePackReads();
      renderer.TakeModelTransformSeconds();
      ps2MoverTime.Clear();
      ps2WorldClipTime.Clear();
      ps2WorldClipCalls = 0;
      ps2BrushProjections = 0;
      ps2BrushProjectionReuses = 0;
      ps2BrushPolygonSweeps = 0;
      ps2BrushPlaneRejectCandidates = 0;
      ps2AuthoritativeTicks = 0;
      ps2PredictedTicks = 0;
    } else {
      ++fpsFrames;
      particleTrianglesPerWindow += particleTriangles;
      gameSeconds += (gameEnd - gameStart).GetSeconds();
      soundSeconds += (soundEnd - soundStart).GetSeconds();
      roomSeconds += (particleStart - roomStart).GetSeconds();
      particleSeconds += (particleEnd - particleStart).GetSeconds();
      worstFrameMs = std::max(worstFrameMs, frameMs);
      const double elapsed = (now - fpsStart).GetSeconds();
      if (elapsed >= 1.0) {
        fps = static_cast<unsigned>(fpsFrames / elapsed + 0.5);
        busyMs = static_cast<unsigned>(std::max(0.0, elapsed - vsyncWait) * 1000.0 / fpsFrames + 0.5);
        vsyncWait = 0;
        worstFrameMsShown = worstFrameMs;
        const double transformSeconds = renderer.TakeModelTransformSeconds();
        // Log every five seconds for hardware logs (serial today, PS2Link later).
        if (++statsSeconds % 5 == 0) {
          TraceRoom("SSPS2 STATS: %u fps, worst %u ms, busy %u ms, %u triangles, sector %ld, %s, heap %ld B",
                    fps, worstFrameMs, busyMs, triangles, static_cast<long>(sector ? sector->bsc_iInWorld : -1),
                    UvModeLabel(), static_cast<long>(mallinfo().uordblks));
          if (diagnostics) {
            sampleHeap=true;
            traceSuppressed();
            TraceRoom("SSPS2 PACING: frames=%u ticks=%u max=%u game_ms=%u wall_ms=%u timer_drop=%u action_drop=%u deferred=%u",
                      fpsFrames, ps2AuthoritativeTicks, peakTicks, ps2AuthoritativeTicks * 50u,
                      unsigned(elapsed * 1000.0), ps2TimerTicksDropped, ps2ServerTicksDropped, ps2DeferredFrames);
            TraceRoom("SSPS2 COST: us/frame movers=%u clip=%u sound=%u rejected=%u/%u",
                      unsigned(ps2MoverTime.GetSeconds()*1000000.0/fpsFrames),
                      unsigned(ps2WorldClipTime.GetSeconds()*1000000.0/fpsFrames),
                      unsigned(soundSeconds*1000000.0/fpsFrames),
                      ps2RejectSweepsOutsidePolygonPlane ? ps2BrushPlaneRejectCandidates : 0u, ps2BrushPolygonSweeps);
          }
          if (!diagnostics || fullTrace) {
            TraceRoom("SSPS2 PROFILE: room/models %u us, model transform %u us, particles %u us, %u texture decodes in %u frames",
                      static_cast<unsigned>(roomSeconds * 1000000.0 / fpsFrames),
                      static_cast<unsigned>(transformSeconds * 1000000.0 / fpsFrames),
                      static_cast<unsigned>(particleSeconds * 1000000.0 / fpsFrames),
                      RoomTextureDecodes() - decodesAtWindowStart, fpsFrames);
            TraceRoom("SSPS2 CPU: game %u us, sound %u us, %u packed texture reads",
                      static_cast<unsigned>(gameSeconds * 1000000.0 / fpsFrames),
                      static_cast<unsigned>(soundSeconds * 1000000.0 / fpsFrames),
                      RoomTexturePackReads() - packReadsAtWindowStart);
            TraceRoom("SSPS2 MOVERS: %u us per frame, world clips %u us per frame, %u clips in %u frames",
                      static_cast<unsigned>(ps2MoverTime.GetSeconds() * 1000000.0 / fpsFrames),
                      static_cast<unsigned>(ps2WorldClipTime.GetSeconds() * 1000000.0 / fpsFrames),
                      ps2WorldClipCalls, fpsFrames);
            TraceRoom("SSPS2 BRUSH PROJECTIONS: %u built, %u reused in %u frames, mode %s",
                      ps2BrushProjections, ps2BrushProjectionReuses, fpsFrames,
                      ps2ReuseStaticBrushProjection ? "on" : "off");
            TraceRoom("SSPS2 COLLISION AUDIT: %u polygon sweeps, %u plane rejects possible, plane %s, sqrtf %s",
                      ps2BrushPolygonSweeps, ps2BrushPlaneRejectCandidates,
                      ps2RejectSweepsOutsidePolygonPlane ? "on" : "off",
                      ps2UseFloatCollisionSqrt ? "on" : "off");
            TraceRoom("SSPS2 SIMULATION: %u authoritative ticks, %u predicted ticks in %u frames",
                      ps2AuthoritativeTicks, ps2PredictedTicks, fpsFrames);
            TraceRoom("SSPS2 FRAME BUDGET: cap %d, capped frames %u, dropped ticks %u, weapon cache %d, sphere %u B",
                      ps2CapServerFrame, ps2ServerCappedFrames, ps2ServerTicksDropped,
                      ps2KeepViewModelTextures, static_cast<unsigned>(sizeof(CMovingSphere)));
            TraceRoom("SSPS2 TICK HANDLERS: %u us per frame",
                      static_cast<unsigned>(tickHandlerSeconds * 1000000.0 / fpsFrames));
            TraceRoom("SSPS2 FX PROFILE: %s, %u particle triangles per frame",
                      effectsLabel(), particleTrianglesPerWindow / fpsFrames);
          }
        }
        fpsFrames = 0;
        peakTicks = 0;
        particleTrianglesPerWindow = 0;
        worstFrameMs = 0;
        fpsStart = now;
        ps2MoverTime.Clear();
        ps2WorldClipTime.Clear();
        ps2WorldClipCalls = 0;
        ps2BrushProjections = 0;
        ps2BrushProjectionReuses = 0;
        ps2BrushPolygonSweeps = 0;
        ps2BrushPlaneRejectCandidates = 0;
        ps2AuthoritativeTicks = 0;
        ps2PredictedTicks = 0;
        roomSeconds = particleSeconds = gameSeconds = soundSeconds = tickHandlerSeconds = 0;
        decodesAtWindowStart = RoomTextureDecodes();
        packReadsAtWindowStart = RoomTexturePackReads();
      }
    }
    RuntimeHudView hudView{*player, view, viewFocal, fps};
    hudView.worstFrameMs = worstFrameMsShown;
    hudView.busyMs = busyMs;
    hudView.diagnostic = UvModeLabel();
    hudView.effects = effectsLabel();
    hudView.vu1Projection = RoomUsedVu1Projection();
    hudView.cinematic = player->m_penCamera != nullptr;
    hudView.widescreen = widescreen;
    hudView.fade = cameraFade;
    HitchFrame hitch{};
    const bool capture = profileHatshepsut && !hudView.cinematic && !loadCheckpoint && !restarted;
    const unsigned hudTriangles = renderer.EndFrame(&hudView, capture ? &hitch : nullptr);
    vsyncWait += renderer.TakeVsyncWait();
    if (capture) {
      hitch.total = (_pTimer->GetHighPrecisionTimer() - tickStart).GetSeconds();
      if (corridorApproach) approachWorstUs = std::max(approachWorstUs, Microseconds(hitch.total));
      if (ps2TraceSector33Entry) {
        tracedSector33 = true;
        TraceRoom("SSPS2 SECTOR 33 ENTRY: frame %u, total %u us, room %u us, sector load %u us, flip %u us, packed %u, decodes %u, approach worst %u us",
                  frames, Microseconds(hitch.total), Microseconds((particleStart-roomStart).GetSeconds()),
                  Microseconds((sectorEnd-sectorStart).GetSeconds()), Microseconds(hitch.flip),
                  RoomTexturePackReads() - startReads, RoomTextureDecodes() - startDecodes, approachWorstUs);
        ClearSector33Prewarm();
      }
      if (sector && sector->bsc_iInWorld == 7) {
        ++chamberFrames;
        chamberReads += RoomTexturePackReads() - startReads;
        chamberDecodes += RoomTextureDecodes() - startDecodes;
      }
      auto& worst = worstHitches[z > -300 ? 0 : z > -324 ? 1 : z > -398 ? 2 : 3];
      if (hitch.total > worst.total) {
        hitch.frame = frames + 1;
        hitch.sector = sector ? sector->bsc_iInWorld : -1;
        hitch.tick = tickSeconds;
        hitch.game = (gameEnd - gameStart).GetSeconds();
        hitch.mover = mover.GetSeconds();
        hitch.clip = clip.GetSeconds();
        hitch.clips = clips;
        hitch.sound = (soundEnd - soundStart).GetSeconds();
        hitch.sectorLoad = (sectorEnd - sectorStart).GetSeconds();
        hitch.room = (particleStart - roomStart).GetSeconds();
        hitch.effects = (now - particleStart).GetSeconds();
        hitch.reads = RoomTexturePackReads() - startReads;
        hitch.decodes = RoomTextureDecodes() - startDecodes;
        hitch.textures = GetRoomTextureTiming();
        worst = hitch;
      }
    }
    health = static_cast<long>(player->GetHealth());
    kills = static_cast<long>(player->m_psLevelStats.ps_iKills);
    if (!hudView.cinematic && hudTriangles > 0 && hudFrames++ == 0) {
      TraceRoom("SSPS2 PLAY: in-game HUD rendered %u triangles", hudTriangles);
    }
    if (throughPortal > 0) ++portalFrames;
    if (background > 0) ++backgroundFrames;
    if (modelTriangles > 0 && modelFrames++ == 0) {
      TraceRoom("SSPS2 PLAY: first model frame submitted %u triangles", modelTriangles);
    }
    if (viewTriangles > 0 && viewModelFrames++ == 0) {
      TraceRoom("SSPS2 PLAY: first-person model rendered %u triangles", viewTriangles);
    }
    if (triangles > 0) {
      if (frames == 0 || sector->bsc_iInWorld != previousSector) {
        TraceRoom("SSPS2 PLAY: presenting sector %ld, %u triangles (%u through portals), %lu textures at %.2f %.2f %.2f",
                  sector->bsc_iInWorld, triangles, throughPortal, static_cast<unsigned long>(renderer.TextureCount()),
                  static_cast<double>(camera.eye(1)), static_cast<double>(camera.eye(2)),
                  static_cast<double>(camera.eye(3)));
        previousSector = sector->bsc_iInWorld;
      }
      lastView = view;
      ++frames;
    }
    HeapFrame();
    if (sampleHeap) HeapSample("stats",previousSector,true);
    if (diagnostics) {
      ServiceTraceLog();
      const bool complete=_pNetwork->IsGameFinished();
      if (complete && !finished) preserve("level-end");
      else if (!dead && health<=0 && !hudView.cinematic) preserve("death");
      else if (frames-lastSave>=360) {
        FlushTraceLog("periodic");
        lastSave=frames;
      }
      dead=health<=0;
      finished=complete;
    }
    if (diagnostics && capture && hudFrames > 1) {
      history[samples++ % historySize] = {
        frames, frameMs, ps2FrameTicks, totalGameUs, us(mover), us(clip),
        us(soundEnd - soundStart), us(sectorEnd - sectorStart), us(particleStart - roomStart),
        us(now - particleStart), RoomTexturePackReads() - startReads, RoomTextureDecodes() - startDecodes,
        sector ? static_cast<long>(sector->bsc_iInWorld) : -1L
      };
      // Let the camera transition fill the ring before arming USB saves.
      if (samples >= historySize && slowFrames.Sample(frameMs, (now - sessionStart).GetSeconds())) {
        ++slowdownEvents;
        dumpHistory("slowdown");
        FlushTraceLog("slowdown");
      }
    }
  }
  HeapSample("exit",previousSector,true);
  HeapStart(false);
  PS2MusicStats();
  PS2BankStop();
  PS2BankReport();
  if (RoomDiagnosticsEnabled()) TraceRoom("SSPS2 TIMER END: slow=%u peak_us=%u reports=%u", slowTimers, timerPeak, timerReports);
  if (frames == 0) throw "no textured frames from the player camera";
  for (unsigned i = 0; i < sizeof(sections) / sizeof(sections[0]); ++i) TraceHitch(sections[i], worstHitches[i]);
  if (profileHatshepsut) {
    TracePoolTextureRequests();
    CapturePoolTextureRequests(false);
  }
  if (poolPrefetchEnabled) renderer.TracePoolPrefetch();
  if (RoomDiagnosticsEnabled()) {
    TraceRoom("SSPS2 POOL STATE: requested=%u ready=%u at_session_exit=1",
              poolPrefetchEnabled ? 1u : 0u, ReadyPackedRoomZoneBytes());
  }
  if (RoomDiagnosticsEnabled()) {
    traceSuppressed();
    dumpHistory("exit");
    TraceUploadSummary();
    TraceRoom("SSPS2 CHAMBER: frames=%u reads=%u decodes=%u", chamberFrames, chamberReads, chamberDecodes);
    TraceRoom("SSPS2 AUDIO END: peak_sfx=%u limited_mixes=%u skipped_segments=%u cached=%ld B",
              ps2PeakEffects, ps2LimitedMixes, ps2SkippedEffects, long(CSoundData::CachedPS2PCMBytes()));
  }
  TraceRoom("SSPS2 PACING END: ticks=%u max=%u timer_drop=%u action_drop=%u deferred=%u",
            sessionTicks, sessionPeak, ps2TimerTicksDropped, ps2ServerTicksDropped, ps2DeferredFrames);
  TraceExitStage("disable_input");
  _pInput->DisableInput();
  TraceRoom("SSPS2 PLAY: final health %ld, level kills %ld, %u checkpoint reloads, EE heap %ld B",
            health, kills, reloads, static_cast<long>(mallinfo().uordblks));
  TraceRoom("SSPS2 PLAY: rendered %u game-camera frames, %u with portals, %u with background, %u with models, %u with detail brushes, %u with first-person models, %u with HUD, final pose %.2f %.2f %.2f yaw %.1f",
            frames, portalFrames, backgroundFrames, modelFrames, brushFrames, viewModelFrames, hudFrames,
            static_cast<double>(lastView.pl_PositionVector(1)),
            static_cast<double>(lastView.pl_PositionVector(2)),
            static_cast<double>(lastView.pl_PositionVector(3)),
            static_cast<double>(lastView.pl_OrientationAngle(1)));
  if (RoomDiagnosticsEnabled()) TraceLogSummary();
  FlushTraceLog();
  return startPressed;
}
