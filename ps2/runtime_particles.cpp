#include <GameMP/StdAfx.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Brushes/Brush.h>
#include <Engine/Graphics/Gfx_wrapper.h>
#include <Engine/Math/Geometry.h>
#include <Engine/World/World.h>

#include "runtime_particles.h"

#include <dmaKit.h>
#include <gsInline.h>
#include <gsTexManager.h>
#include <algorithm>
#include <cmath>

namespace {
constexpr float NearClip = 0.12f;
constexpr unsigned MaxTriangles = 600;
constexpr unsigned MaxRainTriangles = 120;
constexpr unsigned ParticleStagingBudget = 64 * 1024;
constexpr unsigned MaxTextures = 24;

struct ParticleContext {
  GSGLOBAL* gs;
  std::vector<std::unique_ptr<RoomTexture>>& materials;
  float focal;
  RoomDepth layer = RoomDepth::World;
  unsigned triangles = 0;
  unsigned rainTriangles = 0;
  INDEX blend = -1;
};

ParticleContext* active = nullptr;

void SelectBlend(ParticleContext& context, INDEX blend)
{
  if (context.blend == blend) return;
  context.blend = blend;
  auto* gs = context.gs;
  const bool masked = blend == PBT_TRANSPARENT;
  SetRoomDepthWrite(gs, masked);
  gs->PrimAlphaEnable = GS_SETTING_ON;
  gs->Test->ATST = 5;
  gs->Test->AREF = 0x40;
  gs->Test->AFAIL = 0;
  EnsureRoomQueueSpace(gs, 64);
  gsKit_set_test(gs, masked ? GS_ATEST_ON : GS_ATEST_OFF);
  u64 alpha = GS_SETREG_ALPHA(0, 1, 0, 1, 0);
  switch (blend) {
    case PBT_TRANSPARENT: alpha = GS_SETREG_ALPHA(0, 2, 2, 2, 0x80); break;
    case PBT_ADD: alpha = GS_SETREG_ALPHA(0, 2, 2, 1, 0x80); break;
    case PBT_ADDALPHA: alpha = GS_SETREG_ALPHA(0, 2, 0, 1, 0); break;
    case PBT_MULTIPLY: alpha = GS_SETREG_ALPHA(2, 1, 0, 1, 0); break;
  }
  gsKit_set_primalpha(gs, alpha, GS_SETTING_OFF);
}

void EmitParticles(INDEX count, const INDEX_T* indices, const GFXVertex* vertices,
                   const GFXTexCoord* coordinates, const GFXColor* colors)
{
  if (!gfxPS2QuadTexture || gfxPS2ParticleBlend < 0 || active->triangles >= MaxTriangles) return;
  const auto& name = gfxPS2QuadTexture->GetName();
  if (name == "") return;
  auto& context = *active;
  if (context.materials.size() >= MaxTextures && std::none_of(context.materials.begin(),
      context.materials.end(), [&](const auto& texture) { return texture->filename == name; })) {
    TraceSkippedTexture(name, "particle_texture_budget");
    return;
  }
  const bool rain = stricmp(name, "Textures/Effects/Particles/Raindrop.tex") == 0;
  RoomTexture* material = nullptr;
  auto* gs = context.gs;
  GSPRIMSTQPOINT output[96];
  unsigned used = 0;
  const auto submit = [&] {
    if (!used) return true;
    if (!material) {
      try {
        material = FindOrDecodeTexture(name, context.materials, true);
      } catch (const char*) {
        TraceSkippedTexture(name, "particle_decode_failed");
        context.triangles -= used / 3;
        if (rain) context.rainTriangles -= used / 3;
        return false;
      }
      SelectBlend(context, gfxPS2ParticleBlend);
      BindRoomTexture(gs, *material);
    }
    EnsureRoomQueueSpace(gs, used * sizeof(output[0]));
    gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &material->texture, used, output);
    used = 0;
    return true;
  };
  // The engine emits quads as two indexed triangles. Reuse the projection
  // of their shared corners without retaining an entire particle batch.
  struct ProjectedVertex {
    INDEX_T index;
    bool seen = false;
    bool valid = false;
    float x, y;
    GSPRIMSTQPOINT gsPoint;
  };
  ProjectedVertex projected[4];
  const float centerX = gs->Width * 0.5f;
  const float centerY = gs->Height * 0.5f;
  for (INDEX i = 0; i + 2 < count && context.triangles < MaxTriangles; i += 3) {
    if (rain && context.rainTriangles >= MaxRainTriangles) break;
    GSPRIMSTQPOINT triangle[3];
    float left = 4096, top = 4096, right = -4096, bottom = -4096;
    bool valid = true;
    for (unsigned j = 0; j < 3; ++j) {
      const INDEX_T index = indices[i + j];
      auto& cached = projected[index & 3];
      if (!cached.seen || cached.index != index) {
        cached.index = index;
        cached.seen = true;
        const auto& vertex = vertices[index];
        cached.valid = vertex.z <= -NearClip;
        if (cached.valid) {
          const float q = -1.0f / vertex.z;
          cached.x = centerX + context.focal * vertex.x * q;
          cached.y = centerY - context.focal * vertex.y * q;
          cached.valid = std::isfinite(cached.x) && std::isfinite(cached.y);
          if (cached.valid) {
            const auto& c = colors[index].ub;
            const auto& uv = coordinates[index].st;
            cached.gsPoint.xyz2 = vertex_to_XYZ2(gs, cached.x, cached.y,
                                                RoomDepthValue(context.layer, NearClip, q));
            cached.gsPoint.rgbaq = color_to_RGBAQ((c.r + 1) / 2, (c.g + 1) / 2,
                                                (c.b + 1) / 2, (c.a + 1) / 2, q);
            cached.gsPoint.stq = vertex_to_STQ(uv.s * q, uv.t * q);
          }
        }
      }
      if (!cached.valid) {
        valid = false;
        break;
      }
      left = std::min(left, cached.x);
      right = std::max(right, cached.x);
      top = std::min(top, cached.y);
      bottom = std::max(bottom, cached.y);
      triangle[j] = cached.gsPoint;
    }
    if (!valid || right < 0 || left >= gs->Width || bottom < 0 || top >= gs->Height) continue;
    for (const auto& vertex : triangle) output[used++] = vertex;
    ++context.triangles;
    if (rain) ++context.rainTriangles;
    if (used == sizeof(output) / sizeof(output[0]) && !submit()) return;
  }
  submit();
}

class ParticleScope {
public:
  explicit ParticleScope(ParticleContext& context)
  {
    active = &context;
    gfxPS2DrawTriangles = EmitParticles;
    gfxPS2QuadTexture = nullptr;
    gfxPS2ParticleBlend = -1;
  }

  ~ParticleScope()
  {
    auto* gs = active->gs;
    if (active->blend >= 0) {
      SetRoomDepthWrite(gs, true);
      gs->PrimAlphaEnable = GS_SETTING_OFF;
      gsKit_set_test(gs, GS_ATEST_OFF);
    }
    gfxPS2DrawTriangles = nullptr;
    gfxPS2QuadTexture = nullptr;
    gfxPS2ParticleBlend = -1;
    active = nullptr;
  }
};

} // namespace

RuntimeParticles::~RuntimeParticles() { Reset(); }

void RuntimeParticles::Reset()
{
  if (!materials.empty()) dmaKit_wait_fast();
  for (const auto& material : materials) gsKit_TexManager_free(graphics, &material->texture);
  materials.clear();
  candidates.clear();
}

void RuntimeParticles::PreloadHatshepsutImpactTextures()
{
  // The three native images and rain fit under the particle staging budget.
  unsigned loaded = 0;
  for (const auto* path : {"Textures/Effects/Particles/BulletSpark.tex",
                          "Textures/Effects/Particles/SmokeAnim01.tex",
                          "Textures/Effects/Particles/BulletSpray.tex"}) {
    try {
      FindOrDecodeTexture(CTFileName(CTString(path)), materials, true);
      ++loaded;
    } catch (const char* error) {
      TraceRoom("SSPS2 IMPACT PREWARM: %s: %s", path, error);
    }
  }
  TraceRoom("SSPS2 IMPACT PREWARM: %u/3 textures ready", loaded);
}

unsigned RuntimeParticles::Draw(CWorld& world, CEntity& viewer, CEntity& player, const CPlacement3D& placement,
                                float focal, const std::vector<INDEX>& sectors,
                                CEntity* backgroundViewer)
{
  if (sectors.empty()) return 0;
  candidates.clear();
  // These effects can cross portals. Give them room before ambient rain
  // and other emitters consume the shared triangle budget.
  FOREACHINDYNAMICCONTAINER(world.wo_cenEntities, CEntity, entity) {
    if (entity->GetRenderType() == CEntity::RT_EDITORMODEL
        && !(entity->GetFlags() & (ENF_HIDDEN | ENF_DELETED))
        && (IsOfClass(&*entity, "Lightning") || IsOfClass(&*entity, "Effector"))) {
      candidates.push_back(&*entity);
    }
  }
  for (const INDEX sector : sectors) {
    FOREACHDSTOFSRC(world.wo_baBrushes.ba_apbsc[sector]->bsc_rsEntities, CEntity, en_rdSectors, entity)
      if ((entity->GetRenderType() == CEntity::RT_MODEL || entity->GetRenderType() == CEntity::RT_EDITORMODEL)
          && !(entity->GetFlags() & (ENF_HIDDEN | ENF_DELETED))
          && std::find(candidates.begin(), candidates.end(), &*entity) == candidates.end()) {
        candidates.push_back(&*entity);
      }
    ENDFOR
  }
  // The intro camera can view the player's materialization from outside
  // the camera sector. Take the effect emitter from the player entity.
  for (auto* entity : {&player, &viewer}) {
    if (std::find(candidates.begin(), candidates.end(), entity) == candidates.end()) {
      candidates.push_back(entity);
    }
  }
  CRaster raster(graphics->Width, graphics->Height, 0);
  ParticleContext context{graphics, materials, focal};
  ParticleScope scope(context);
  for (auto layer : {RoomDepth::Background, RoomDepth::World}) {
    if (layer == RoomDepth::Background && !backgroundViewer) continue;
    context.layer = layer;
    CPerspectiveProjection3D projection;
    projection.FOVL() = std::atan(graphics->Width * 0.5f / focal) * (360.0f / 3.14159265f);
    projection.ScreenBBoxL() = FLOATaabbox2D(FLOAT2D(0, 0), FLOAT2D(graphics->Width, graphics->Height));
    projection.FrontClipDistanceL() = NearClip;
    projection.AspectRatioL() = 1.0f;
    projection.ViewerPlacementL() = placement;
    if (layer == RoomDepth::Background) {
      auto& view = projection.ViewerPlacementL();
      view.pl_PositionVector = FLOAT3D(0, 0, 0);
      view.RelativeToAbsoluteSmooth(backgroundViewer->GetLerpedPlacement());
    }
    projection.Prepare();
    CAnyProjection3D any;
    any = projection;
    Particle_PrepareSystem(&raster.ra_MainDrawPort, any);
    for (CEntity* entity : candidates) {
      if (static_cast<bool>(entity->GetFlags() & ENF_BACKGROUND) != (layer == RoomDepth::Background)) continue;
      Particle_PreparePS2Entity(placement.pl_PositionVector - entity->GetPlacement().pl_PositionVector,
                               NearClip, focal, &viewer);
      const unsigned before = context.triangles;
      entity->RenderParticles();
      static bool tracedIntroLightning = false;
      static bool tracedPlayLightning = false;
      if (context.triangles > before && IsOfClass(entity, "Lightning")) {
        const bool intro = IsOfClass(&viewer, "Camera");
        auto& traced = intro ? tracedIntroLightning : tracedPlayLightning;
        if (!traced) {
          TraceRoom("SSPS2 PARTICLES: %s lightning submitted %u triangles",
                    intro ? "cinematic" : "gameplay", context.triangles - before);
          traced = true;
        }
      }
    }
    Particle_PrepareEntity(0, FALSE, FALSE, nullptr);
    Particle_EndSystem(FALSE);
    gfxResetArrays();
  }
  return context.triangles;
}

void RuntimeParticles::TrimTextures()
{
  ReleaseUploadedRoomTextures(materials, ParticleStagingBudget);
}
