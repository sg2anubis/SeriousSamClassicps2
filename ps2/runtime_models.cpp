#include <GameMP/StdAfx.h>
#define DECL_DLL
#include <Entities/PlayerWeapons.h>
#include <Entities/BasicEffects.h>
#undef DECL_DLL
#include <Engine/Brushes/Brush.h>
#include <Engine/Math/Geometry.h>
#include <Engine/Graphics/RenderScene.h>
#include <Engine/Models/ModelData.h>
#include <Engine/Models/Model_internal.h>
#include <Engine/World/World.h>

#include "runtime_models.h"

#include <dmaKit.h>
#include <gsTexManager.h>
#include <algorithm>
#include <cmath>

namespace {

constexpr std::size_t MaxActiveModelTextures = 14;
constexpr std::size_t MaxCachedModelTextures = 20;
constexpr INDEX MaxModelTriangles = 1800;
constexpr INDEX MaxCutsceneModelTriangles = 2600;
constexpr std::size_t ModelVerticesPerBatch = 192;

void ModelRotation(FLOATmatrix3D& rotation, const CPlacement3D& placement,
                   const CameraTransform& camera, ULONG flags)
{
  MakeRotationMatrixFast(rotation, placement.pl_OrientationAngle);
  if (!(flags & (MF_FACE_FORWARD | MF_HALF_FACE_FORWARD))) return;
  FLOAT3D x, y, z;
  if (flags & MF_HALF_FACE_FORWARD) {
    y = FLOAT3D(rotation(1, 2), rotation(2, 2), rotation(3, 2));
    x = camera.forward * y;
    if (x.Length() <= 0.001f) x = camera.right;
    else x.Normalize();
    z = y * x;
  } else {
    const float sinPitch = -rotation(2, 3);
    const float cosPitch = sqrtf(Max(0.0f, 1.0f - sinPitch * sinPitch));
    const float sine = cosPitch > 0.001f ? rotation(2, 1) / cosPitch : 0.0f;
    const float cosine = cosPitch > 0.001f ? rotation(2, 2) / cosPitch : 1.0f;
    x = camera.right * cosine + camera.up * sine;
    y = camera.up * cosine - camera.right * sine;
    z = -camera.forward;
  }
  for (INDEX axis = 1; axis <= 3; ++axis) {
    rotation(axis, 1) = x(axis);
    rotation(axis, 2) = y(axis);
    rotation(axis, 3) = z(axis);
  }
}

bool VisibleSurface(const MappingSurface& surface, ULONG colorMask)
{
  return (surface.ms_sttTranslucencyType == STT_OPAQUE || surface.ms_sttTranslucencyType == STT_TRANSPARENT
      || surface.ms_sttTranslucencyType == STT_TRANSLUCENT || surface.ms_sttTranslucencyType == STT_ADD)
      && (surface.ms_ulRenderingFlags & SRF_DIFFUSE)
      && !(surface.ms_ulRenderingFlags & SRF_INVISIBLE)
      && (colorMask & surface.ms_ulOnColor) && !(colorMask & surface.ms_ulOffColor);
}

std::vector<DrawSurface>* ModelSurfaces(RoomScene& scene, const CTFileName& name,
                                        bool alphaTest, unsigned blend, CTextureData* fire)
{
  auto it = std::find_if(scene.models.begin(), scene.models.end(), [&](const RoomMesh& mesh) {
    const auto& surface = mesh.surfaces.front();
    return surface.material->filename == name && surface.alphaTest == alphaTest && surface.style.blend == blend;
  });
  const auto hasVertices = [](const RoomMesh& mesh) {
    return std::any_of(mesh.surfaces.begin(), mesh.surfaces.end(), [](const auto& draw) {
      return !draw.mesh.empty();
    });
  };
  if (it != scene.models.end() && hasVertices(*it)) return &it->surfaces;
  if (std::count_if(scene.models.begin(), scene.models.end(), hasVertices) >= MaxActiveModelTextures) {
    return nullptr;
  }
  if (it != scene.models.end()) return &it->surfaces;
  if (scene.models.size() >= MaxCachedModelTextures) {
    const auto idle = std::find_if_not(scene.models.begin(), scene.models.end(), hasVertices);
    if (idle == scene.models.end()) return nullptr;
    scene.models.erase(idle);
  }
  auto* material = fire ? FindRoomFireTexture(*fire, scene)
      : FindOrDecodeTexture(name, scene.materials, alphaTest || blend == STXF_BLEND_ALPHA);
  scene.models.push_back({-1, {{material, {}, {}, alphaTest}}});
  auto& batch = scene.models.back().surfaces.front();
  batch.style.blend = blend;
  batch.mesh.reserve(ModelVerticesPerBatch);
  if (alphaTest) TraceRoom("SSPS2 MODEL: alpha mask %s", static_cast<const char*>(name));
  return &scene.models.back().surfaces;
}

INDEX ModelMip(CModelObject& model, const CModelData& data, const FLOAT* factor, INDEX coarser)
{
  const INDEX mip = factor ? model.GetMipModel(*factor) : 0;
  if (!coarser || !model.IsAutoMipModeling() || mip < 0 || mip >= data.md_MipCt) return mip;
  return Min(mip + coarser, data.md_MipCt - 1);
}

INDEX ModelBodyTriangles(const CModelObject& model, const CModelData& data, INDEX mip)
{
  if (mip < 0 || mip >= data.md_MipCt) return 0;
  INDEX triangles = 0;
  const auto& info = data.md_MipInfos[mip];
  for (INDEX i = 0; i < info.mmpi_MappingSurfaces.Count(); ++i) {
    const auto& surface = info.mmpi_MappingSurfaces[i];
    if (VisibleSurface(surface, model.mo_ColorMask)) triangles += surface.ms_ctSrfEl / 3;
  }
  return triangles;
}

INDEX ModelTreeTriangles(CModelObject& model, FLOAT factor, INDEX coarser, unsigned depth = 0)
{
  const auto* data = model.GetData();
  if (!data || data->md_MipCt < 1 || !model.IsModelVisible(factor)) return 0;
  INDEX triangles = ModelBodyTriangles(model, *data, ModelMip(model, *data, &factor, coarser));
  if (depth < 4) {
    FOREACHINLIST(CAttachmentModelObject, amo_lnInMain, model.mo_lhAttachments, attachment) {
      triangles += ModelTreeTriangles(attachment->amo_moModelObject, factor, coarser, depth + 1);
    }
  }
  return triangles;
}

void ClearModelVertices(RoomScene& scene)
{
  for (auto& mesh : scene.models) {
    for (auto& surface : mesh.surfaces) surface.mesh.clear();
  }
}

unsigned ProjectModelSurfaces(GSGLOBAL* gs, const CameraTransform& camera, RoomScene& scene,
                              RoomDepth depth, float clip)
{
  unsigned triangles = 0;
  for (const bool translucent : {false, true}) {
    for (auto& mesh : scene.models) {
      if ((mesh.surfaces.front().style.blend != STXF_BLEND_OPAQUE) != translucent) continue;
      triangles += ProjectRoom(gs, camera, mesh.surfaces, nullptr, 0, depth, clip, RoomOutput::Immediate);
    }
  }
  return triangles;
}

} // namespace

bool ps2BiasEnemyLod = false;

unsigned RuntimeModels::Project(GSGLOBAL* gs, const CameraTransform& camera, CBrushSector& sector,
                                CEntity* viewer, RoomScene& scene, CEntity* priorityActor)
{
  ClearModelVertices(scene);
  INDEX trianglesLeft = priorityActor ? MaxCutsceneModelTriangles : MaxModelTriangles;
  const float horizontal = gs->Width * 0.5f / camera.focal;
  const float vertical = gs->Height * 0.5f / camera.focal;

  struct Candidate {
    CEntity* entity;
    CModelObject* model;
    CPlacement3D placement;
    float factor;
    float depth;
    bool enemy;
    bool teleport;
  };
  std::vector<Candidate> candidates;
  const auto collectEntity = [&](CEntity* entity, bool actorsOnly) {
    if (entity == viewer || entity->GetRenderType() != CEntity::RT_MODEL
        || (entity->en_ulFlags & (ENF_BACKGROUND | ENF_DELETED | ENF_HIDDEN))) return;
    const bool enemy = (entity->en_ulFlags & ENF_ALIVE) && IsDerivedFromClass(entity, "Enemy Base");
    const bool teleport = IsOfClass(entity, "Basic Effect")
        && static_cast<const CBasicEffect*>(entity)->m_betType == BET_TELEPORT;
    if (actorsOnly && ((!enemy && !teleport) || std::any_of(candidates.begin(), candidates.end(),
        [&](const Candidate& item) { return item.entity == entity; }))) return;
    const CPlacement3D placement = entity->GetLerpedPlacement();
    const auto center = camera.ToCamera(placement.pl_PositionVector - camera.eye);
    const float radius = Max(entity->en_fSpatialClassificationRadius, enemy ? 2.0f : 0.2f);
    const float farDepth = center(3) + radius;
    if (farDepth <= 0.1f || center(3) > (enemy ? 124.0f : 70.0f)
        || std::fabs(center(1)) > farDepth * horizontal + radius
        || std::fabs(center(2)) > farDepth * vertical + radius) return;

    CModelObject* const model = entity->GetModelForRendering();
    const CModelData* const data = model ? model->GetData() : nullptr;
    if (!data || data->md_MipCt < 1 || data->md_FramesCt < 1) return;

    float factor = Log2(1024.0f * Max(center(3), 0.12f) / camera.focal);
    entity->AdjustMipFactor(factor);
    if (ps2BiasEnemyLod && enemy && entity != priorityActor) {
      if (center(3) > 18.0f) factor += 1.5f;
      if (center(3) > 30.0f) factor += 1.0f;
    }
    if (entity == priorityActor) {
      AppendModelTree(*model, placement, camera, scene, trianglesLeft, 0, &factor);
      return;
    }
    if (!model->IsModelVisible(factor)) return;
    candidates.push_back({entity, model, placement, factor, center(3), enemy, teleport});
  };
  if (priorityActor) {
    FOREACHDSTOFSRC(sector.bsc_rsEntities, CEntity, en_rdSectors, entity)
      if (entity == priorityActor) {
        collectEntity(entity, false);
        break;
      }
    ENDFOR
  }
  FOREACHDSTOFSRC(sector.bsc_rsEntities, CEntity, en_rdSectors, entity)
    if (trianglesLeft == 0) break;
    if (entity != priorityActor) collectEntity(entity, false);
  ENDFOR

  auto& sectors = sector.bsc_pbmBrushMip->bm_pbrBrush->br_penEntity->GetWorld()->wo_baBrushes.ba_apbsc;
  for (const INDEX index : scene.visibleSectors) {
    if (index == sector.bsc_iInWorld) continue;
    FOREACHDSTOFSRC(sectors[index]->bsc_rsEntities, CEntity, en_rdSectors, entity)
      if (entity != priorityActor) collectEntity(entity, true);
    ENDFOR
  }

  std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
    if (a.enemy != b.enemy) return a.enemy;
    if (a.teleport != b.teleport) return a.teleport;
    return a.enemy && a.depth < b.depth;
  });
  INDEX enemiesLeft = std::count_if(candidates.begin(), candidates.end(), [](const Candidate& item) {
    return item.enemy;
  });
  for (const auto& item : candidates) {
    if (trianglesLeft == 0) break;
    if (!item.enemy) {
      const INDEX before = trianglesLeft;
      AppendModelTree(*item.model, item.placement, camera, scene, trianglesLeft, 0, &item.factor);
      static bool tracedTeleport = false;
      if (item.teleport && trianglesLeft < before && !tracedTeleport) {
        TraceRoom("SSPS2 SPAWN: teleport mesh submitted %ld triangles",
                  static_cast<long>(before - trianglesLeft));
        tracedTeleport = true;
      }
      continue;
    }

    // Split the remaining enemy budget before decorations draw. Choose a LOD
    // for the whole model tree, so a small attachment can't outlive its body.
    INDEX share = trianglesLeft / enemiesLeft--;
    const INDEX available = share;
    INDEX bodyMip = -1;
    const auto& data = *item.model->GetData();
    for (INDEX coarser = 0; coarser < MAX_MODELMIPS; ++coarser) {
      const INDEX mip = ModelMip(*item.model, data, &item.factor, coarser);
      const INDEX body = ModelBodyTriangles(*item.model, data, mip);
      if (body > 0 && body <= share && bodyMip < 0) bodyMip = mip;
      const INDEX needed = ModelTreeTriangles(*item.model, item.factor, coarser);
      if (needed <= 0) break;
      if (needed > share) continue;
      AppendModelTree(*item.model, item.placement, camera, scene, share, 0, &item.factor, coarser, true);
      break;
    }
    if (available == share && bodyMip >= 0) {
      AppendModel(*item.model, item.placement, camera, bodyMip, scene, share, item.model->mo_colBlendColor);
    }
    trianglesLeft -= available - share;
    static unsigned traces = 0;
    if (RoomDiagnosticsVerbose() && traces < 32 && share < available) {
      TraceRoom("SSPS2 ENEMY DRAW: entity %lu submitted %ld triangles at %ld m",
                static_cast<unsigned long>(item.entity->en_ulID),
                static_cast<long>(available - share), static_cast<long>(item.depth));
      ++traces;
    }
  }
  return ProjectModelSurfaces(gs, camera, scene, RoomDepth::World, 0.12f);
}

double RuntimeModels::TakeTransformSeconds()
{
  const double seconds = transformSeconds;
  transformSeconds = 0;
  return seconds;
}

#ifdef SSPS2_MODEL_VU0
void RuntimeModels::TransformVu0(const FLOATmatrix3D& r, const FLOAT3D& origin)
{
  if (points.empty()) return;
  const ModelPoint axes[4] = {{r(1, 1), r(2, 1), r(3, 1), 0},
                             {r(1, 2), r(2, 2), r(3, 2), 0},
                             {r(1, 3), r(2, 3), r(3, 3), 0},
                             {origin(1), origin(2), origin(3), 1}};
  auto* vertex = points.data();
  const auto* end = vertex + points.size();
  static bool checked = false;
  const auto first = points.front();
  // One column load per model. VU0 applies the 3x4 affine matrix in
  // place, with no interprocessor transfers or changes to the VU1 path.
  asm volatile(R"(
    lqc2 $vf1,  0(%1)
    lqc2 $vf2, 16(%1)
    lqc2 $vf3, 32(%1)
    lqc2 $vf4, 48(%1)
  1:
    lqc2 $vf5,  0(%0)
    vmulax.xyz $ACC, $vf1, $vf5x
    vmadday.xyz $ACC, $vf2, $vf5y
    vmaddaz.xyz $ACC, $vf3, $vf5z
    vmaddw.xyz $vf6, $vf4, $vf0w
    sqc2 $vf6,  0(%0)
    addiu %0, %0, 16
    bne %0, %2, 1b
    nop
  )"
      : "+&r"(vertex) : "r"(axes), "r"(end) : "memory");
  if (!checked) {
    const auto expected = FLOAT3D(first.x, first.y, first.z) * r + origin;
    const auto actual = points.front();
    const auto error = (expected - FLOAT3D(actual.x, actual.y, actual.z)).Length();
    if (!(error < 0.001f)) throw "VU0 model transform disagrees with the EE";
    TraceRoom("SSPS2 MODEL VU0: checked first transformed vertex against the EE");
    checked = true;
  }
}
#endif

void RuntimeModels::AppendModel(CModelObject& model, const CPlacement3D& placement,
                                const CameraTransform& camera, INDEX mipIndex,
                                RoomScene& scene, INDEX& trianglesLeft, COLOR color)
{
  const CModelData* const data = model.GetData();
  if (!data || mipIndex < 0 || mipIndex >= data->md_MipCt || data->md_FramesCt < 1 || !(color & CT_AMASK)) return;
  CTextureData* texture = static_cast<CTextureData*>(model.mo_toTexture.GetData());
  // Fire03's base image is a palette. Its authored animation turns that
  // palette into the texture sampled by the torch model.
  CTextureData* fire = nullptr;
  if (texture && texture->td_ptegEffect) {
    if (stricmp(texture->GetName(), "Models/Effects/Fire03/Fire.tex") == 0) fire = texture;
    else texture = texture->td_ptdBaseTexture;
  }
  if (!texture || texture->GetName() == "") return;

  const auto& mip = data->md_MipInfos[mipIndex];
  const INDEX visibleTriangles = ModelBodyTriangles(model, *data, mipIndex);
  if (visibleTriangles <= 0 || visibleTriangles > trianglesLeft) return;

  INDEX first, next;
  FLOAT fraction;
  model.GetFrame(first, next, fraction);
  if (first < 0 || first >= data->md_FramesCt || next < 0 || next >= data->md_FramesCt) return;
  const CTimerValue transformStart = _pTimer->GetHighPrecisionTimer();
  FLOATmatrix3D rotation;
  ModelRotation(rotation, placement, camera, data->md_Flags);
  const FLOAT3D stretch(data->md_Stretch(1) * model.mo_Stretch(1),
                        data->md_Stretch(2) * model.mo_Stretch(2),
                        data->md_Stretch(3) * model.mo_Stretch(3));
  const auto decode = [&](const auto& point) {
    return FLOAT3D((point(1) - data->md_vCompressedCenter(1)) * stretch(1),
                   (point(2) - data->md_vCompressedCenter(2)) * stretch(2),
                   (point(3) - data->md_vCompressedCenter(3)) * stretch(3));
  };
  points.resize(mip.mmpi_auwMipToMdl.Count());
  const auto transformFrames = [&](const auto* source, const auto* target, auto coordinate) {
    for (INDEX i = 0; i < mip.mmpi_auwMipToMdl.Count(); ++i) {
      const INDEX vertex = mip.mmpi_auwMipToMdl[i];
      auto point = decode(source[vertex].*coordinate);
      if (source != target) {
        const auto nextPoint = decode(target[vertex].*coordinate);
        point += (nextPoint - point) * fraction;
      }
#ifdef SSPS2_MODEL_VU0
      points[i] = {point(1), point(2), point(3), 1};
#else
      points[i] = point * rotation + placement.pl_PositionVector;
#endif
    }
  };
  if (fraction <= 0) next = first;
  if (data->md_Flags & MF_COMPRESSED_16BIT) {
    transformFrames(&data->md_FrameVertices16[first * data->md_VerticesCt],
                    &data->md_FrameVertices16[next * data->md_VerticesCt],
                    &ModelFrameVertex16::mfv_SWPoint);
  } else {
    const auto* frames = &data->md_FrameVertices8[0];
    transformFrames(frames + first * data->md_VerticesCt, frames + next * data->md_VerticesCt,
                    &ModelFrameVertex8::mfv_SBPoint);
  }

#ifdef SSPS2_MODEL_VU0
  TransformVu0(rotation, placement.pl_PositionVector);
#endif
  transformSeconds += (_pTimer->GetHighPrecisionTimer() - transformStart).GetSeconds();

  INDEX start = 0;
  for (INDEX i = 0; i < mip.mmpi_MappingSurfaces.Count(); ++i) {
    const auto& surface = mip.mmpi_MappingSurfaces[i];
    const INDEX count = surface.ms_ctSrfEl;
    if (count < 0 || count > mip.mmpi_aiElements.Count() - start || count % 3 != 0) break;
    if (count > 0 && count / 3 <= trianglesLeft && VisibleSurface(surface, model.mo_ColorMask)) {
      const COLOR tint = MulColors(color, surface.ms_colDiffuse);
      if (!(tint & CT_AMASK)) {
        start += count;
        continue;
      }
      const bool fades = (tint & CT_AMASK) < CT_OPAQUE;
      const unsigned blend = surface.ms_sttTranslucencyType == STT_ADD ? STXF_BLEND_ADD
        : fades || surface.ms_sttTranslucencyType == STT_TRANSLUCENT ? STXF_BLEND_ALPHA : STXF_BLEND_OPAQUE;
      const bool alphaTest = !fades && surface.ms_sttTranslucencyType == STT_TRANSPARENT;
      auto* const batches = ModelSurfaces(scene, texture->GetName(), alphaTest, blend, fire);
      if (!batches) {
        start += count;
        continue;
      }
      auto* const material = batches->front().material;
      if (fire && !UpdateRoomFireTexture(*material, *fire)) {
        start += count;
        continue;
      }
      auto batch = batches->end();
      for (INDEX element = start; element < start + count; ++element) {
        if (batch == batches->end() || batch->mesh.size() == ModelVerticesPerBatch) {
          batch = std::find_if(batches->begin(), batches->end(), [&](const DrawSurface& item) {
            return item.mesh.empty() || (item.style.tint == tint && item.mesh.size() < ModelVerticesPerBatch);
          });
          if (batch == batches->end()) {
            batches->push_back({material, {}, {}, alphaTest});
            batch = batches->end() - 1;
            batch->mesh.reserve(ModelVerticesPerBatch);
          }
          batch->style.tint = tint;
          batch->style.blend = blend;
        }
        const INDEX srf = mip.mmpi_aiElements[element];
        const INDEX vertex = mip.mmpi_auwSrfToMip[srf];
        const auto& uv = mip.mmpi_avmexTexCoord[srf];
#ifdef SSPS2_MODEL_VU0
        const auto& point = points[vertex];
        batch->mesh.push_back({{point.x, point.y, point.z}, uv(1), uv(2)});
#else
        batch->mesh.push_back({points[vertex], uv(1), uv(2)});
#endif
      }
      trianglesLeft -= count / 3;
    }
    start += count;
  }
}

void RuntimeModels::AppendModelTree(CModelObject& model, const CPlacement3D& placement,
                                    const CameraTransform& camera, RoomScene& scene, INDEX& trianglesLeft, unsigned depth, const FLOAT* mipFactor,
                                    INDEX coarser, bool requireBody, COLOR parentColor)
{
  const auto* data = model.GetData();
  if (!data || data->md_MipCt < 1 || (mipFactor && !model.IsModelVisible(*mipFactor))) return;
  const COLOR color = MulColors(parentColor, model.mo_colBlendColor);
  if (!(color & CT_AMASK)) return;
  const INDEX previous = trianglesLeft;
  AppendModel(model, placement, camera, ModelMip(model, *data, mipFactor, coarser), scene, trianglesLeft, color);
  if (depth == 4 || trianglesLeft == 0 || (requireBody && trianglesLeft == previous)) return;
  FOREACHINLIST(CAttachmentModelObject, amo_lnInMain, model.mo_lhAttachments, attachment) {
    auto attached = model.GetAttachmentPlacement(*attachment);
    attached.RelativeToAbsoluteSmooth(placement);
    AppendModelTree(attachment->amo_moModelObject, attached, camera, scene, trianglesLeft, depth + 1, mipFactor,
                    coarser, requireBody, color);
  }
}

// Opt-in for the same-disc weapon-switch comparison.
bool ps2KeepViewModelTextures = true;

unsigned RuntimeModels::ProjectViewModel(GSGLOBAL* gs, CPlayer& player, RoomScene& scene,
                                         INDEX& activeWeapon)
{
  if (!player.m_penWeapons || player.m_penCamera || player.m_iViewState != PVT_PLAYEREYES) return 0;
  auto& weapons = static_cast<CPlayerWeapons&>(*player.m_penWeapons);
  if (weapons.m_iCurrentWeapon != activeWeapon) {
    scene.models.clear();
    if (!ps2KeepViewModelTextures || scene.materials.size() >= MaxCachedModelTextures) {
      dmaKit_wait_fast();
      for (const auto& material : scene.materials) gsKit_TexManager_free(gs, &material->texture);
      scene.materials.clear();
    }
    activeWeapon = weapons.m_iCurrentWeapon;
  }
  ClearModelVertices(scene);
  CPlacement3D placement;
  FLOAT fov, clip;
  if (!weapons.GetFirstPersonModelPlacement(FALSE, placement, fov, clip)) return 0;
  weapons.ControlFlareAttachment();
  if (activeWeapon == WEAPON_MINIGUN) weapons.RotateMinigun();
  const float tangent = std::tan(Clamp(fov, 1.0f, 160.0f) * 3.14159265f / 360.0f);
  const CameraTransform camera{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1},
                               gs->Width * 0.5f / tangent};
  INDEX trianglesLeft = MaxModelTriangles;
  AppendModelTree(weapons.m_moWeapon, placement, camera, scene, trianglesLeft, 0, nullptr);
  CPlacement3D second;
  FLOAT secondFov, secondClip;
  if (weapons.GetFirstPersonModelPlacement(TRUE, second, secondFov, secondClip)) {
    AppendModelTree(weapons.m_moWeaponSecond, second, camera, scene, trianglesLeft, 0, nullptr);
  }

  return ProjectModelSurfaces(gs, camera, scene, RoomDepth::ViewModel, Max(0.02f, clip));
}
