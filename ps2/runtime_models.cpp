#include <GameMP/StdAfx.h>
#define DECL_DLL
#include <Entities/PlayerWeapons.h>
#undef DECL_DLL
#include <Engine/Brushes/Brush.h>
#include <Engine/Math/Geometry.h>
#include <Engine/Models/ModelData.h>
#include <Engine/Models/Model_internal.h>

#include "runtime_models.h"

#include <dmaKit.h>
#include <gsTexManager.h>
#include <algorithm>
#include <cmath>

namespace {

constexpr std::size_t MaxModelTextures = 8;
constexpr INDEX MaxModelTriangles = 1800;
constexpr INDEX MaxCutsceneModelTriangles = 2600;
constexpr std::size_t ModelVerticesPerBatch = 192;

bool VisibleSurface(const MappingSurface& surface, ULONG colorMask)
{
  return (surface.ms_sttTranslucencyType == STT_OPAQUE || surface.ms_sttTranslucencyType == STT_TRANSPARENT)
      && (surface.ms_ulRenderingFlags & SRF_DIFFUSE)
      && !(surface.ms_ulRenderingFlags & SRF_INVISIBLE)
      && (colorMask & surface.ms_ulOnColor) && !(colorMask & surface.ms_ulOffColor);
}

std::vector<DrawSurface>* ModelSurfaces(RoomScene& scene, const CTFileName& name, bool alphaTest)
{
  auto it = std::find_if(scene.models.begin(), scene.models.end(), [&](const RoomMesh& mesh) {
    const auto& surface = mesh.surfaces.front();
    return surface.material->filename == name && surface.alphaTest == alphaTest;
  });
  if (it != scene.models.end()) return &it->surfaces;
  if (scene.models.size() == MaxModelTextures) return nullptr;
  auto* material = FindOrDecodeTexture(name, scene.materials, alphaTest);
  scene.models.push_back({-1, {{material, {}, {}, alphaTest}}});
  scene.models.back().surfaces.front().mesh.reserve(ModelVerticesPerBatch);
  if (alphaTest) TraceRoom("SSPS2 MODEL: alpha mask %s", static_cast<const char*>(name));
  return &scene.models.back().surfaces;
}

INDEX ModelMip(CModelObject& model, const CModelData& data, const FLOAT* factor, INDEX coarser)
{
  const INDEX mip = factor ? model.GetMipModel(*factor) : 0;
  if (!coarser || !model.IsAutoMipModeling() || mip < 0 || mip >= data.md_MipCt) return mip;
  return Min(mip + coarser, data.md_MipCt - 1);
}

INDEX ModelTreeTriangles(CModelObject& model, FLOAT factor, INDEX coarser, unsigned depth = 0)
{
  const auto* data = model.GetData();
  if (!data || data->md_MipCt < 1 || !model.IsModelVisible(factor)) return 0;
  const INDEX mip = ModelMip(model, *data, &factor, coarser);
  INDEX triangles = 0;
  if (mip >= 0 && mip < data->md_MipCt) {
    triangles = Max(INDEX(0), data->md_MipInfos[mip].mmpi_ctTriangles);
  }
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
  for (auto& mesh : scene.models) {
    triangles += ProjectRoom(gs, camera, mesh.surfaces, nullptr, 0, depth, clip, RoomOutput::Immediate);
  }
  return triangles;
}

} // namespace

unsigned RuntimeModels::Project(GSGLOBAL* gs, const CameraTransform& camera, CBrushSector& sector,
                                CEntity* viewer, RoomScene& scene, CEntity* priorityActor)
{
  ClearModelVertices(scene);
  INDEX trianglesLeft = priorityActor ? MaxCutsceneModelTriangles : MaxModelTriangles;
  const float horizontal = gs->Width * 0.5f / camera.focal;
  const float vertical = gs->Height * 0.5f / camera.focal;

  struct Candidate {
    CModelObject* model;
    CPlacement3D placement;
    float factor;
    float depth;
    bool enemy;
  };
  std::vector<Candidate> candidates;
  const auto collectEntity = [&](CEntity* entity) {
    if (entity == viewer || entity->GetRenderType() != CEntity::RT_MODEL
        || (entity->en_ulFlags & (ENF_BACKGROUND | ENF_DELETED | ENF_HIDDEN))) return;
    const CPlacement3D placement = entity->GetLerpedPlacement();
    const auto center = camera.ToCamera(placement.pl_PositionVector - camera.eye);
    const float radius = Max(entity->en_fSpatialClassificationRadius, 0.2f);
    const float farDepth = center(3) + radius;
    if (farDepth <= 0.1f || center(3) > 70.0f
        || std::fabs(center(1)) > farDepth * horizontal + radius
        || std::fabs(center(2)) > farDepth * vertical + radius) return;

    CModelObject* const model = entity->GetModelForRendering();
    const CModelData* const data = model ? model->GetData() : nullptr;
    if (!data || data->md_MipCt < 1 || data->md_FramesCt < 1
        || (data->md_Flags & (MF_FACE_FORWARD | MF_HALF_FACE_FORWARD))) return;

    float factor = Log2(1024.0f * Max(center(3), 0.12f) / camera.focal);
    entity->AdjustMipFactor(factor);
    if (priorityActor) {
      AppendModelTree(*model, placement, scene, trianglesLeft, 0, &factor);
      return;
    }
    if (!model->IsModelVisible(factor)) return;
    const bool enemy = (entity->en_ulFlags & ENF_ALIVE) && IsDerivedFromClass(entity, "Enemy Base");
    candidates.push_back({model, placement, factor, center(3), enemy});
  };
  if (priorityActor) {
    FOREACHDSTOFSRC(sector.bsc_rsEntities, CEntity, en_rdSectors, entity)
      if (entity == priorityActor) {
        collectEntity(entity);
        break;
      }
    ENDFOR
  }
  FOREACHDSTOFSRC(sector.bsc_rsEntities, CEntity, en_rdSectors, entity)
    if (trianglesLeft == 0) break;
    if (entity != priorityActor) collectEntity(entity);
  ENDFOR

  std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
    if (a.enemy != b.enemy) return a.enemy;
    return a.enemy && a.depth < b.depth;
  });
  INDEX enemiesLeft = std::count_if(candidates.begin(), candidates.end(), [](const Candidate& item) {
    return item.enemy;
  });
  for (const auto& item : candidates) {
    if (trianglesLeft == 0) break;
    if (!item.enemy) {
      AppendModelTree(*item.model, item.placement, scene, trianglesLeft, 0, &item.factor);
      continue;
    }

    // Split the remaining enemy budget before decorations draw. Choose a LOD
    // for the whole model tree, so a small attachment can't outlive its body.
    INDEX share = trianglesLeft / enemiesLeft--;
    for (INDEX coarser = 0; coarser < MAX_MODELMIPS; ++coarser) {
      const INDEX needed = ModelTreeTriangles(*item.model, item.factor, coarser);
      if (needed <= 0) break;
      if (needed > share) continue;
      const INDEX available = share;
      AppendModelTree(*item.model, item.placement, scene, share, 0, &item.factor, coarser, true);
      trianglesLeft -= available - share;
      if (coarser && available != share) {
        static bool traced = false;
        if (!traced) {
          TraceRoom("SSPS2 ENEMY LOD: fitted full model tree at +%ld mip levels (%ld triangles budgeted)",
                    static_cast<long>(coarser), static_cast<long>(needed));
          traced = true;
        }
      }
      break;
    }
  }
  return ProjectModelSurfaces(gs, camera, scene, RoomDepth::World, 0.12f);
}

void RuntimeModels::AppendModel(CModelObject& model, const CPlacement3D& placement, INDEX mipIndex,
                                RoomScene& scene, INDEX& trianglesLeft)
{
  const CModelData* const data = model.GetData();
  if (!data || mipIndex < 0 || mipIndex >= data->md_MipCt || data->md_FramesCt < 1) return;
  CTextureData* texture = static_cast<CTextureData*>(model.mo_toTexture.GetData());
  if (texture && texture->td_ptegEffect) texture = texture->td_ptdBaseTexture;
  if (!texture || texture->GetName() == "") return;

  const auto& mip = data->md_MipInfos[mipIndex];
  if (mip.mmpi_ctTriangles <= 0 || mip.mmpi_ctTriangles > trianglesLeft) return;

  INDEX first, next;
  FLOAT fraction;
  model.GetFrame(first, next, fraction);
  if (first < 0 || first >= data->md_FramesCt || next < 0 || next >= data->md_FramesCt) return;
  FLOATmatrix3D rotation;
  MakeRotationMatrixFast(rotation, placement.pl_OrientationAngle);
  points.resize(mip.mmpi_auwMipToMdl.Count());
  for (INDEX i = 0; i < mip.mmpi_auwMipToMdl.Count(); ++i) {
    const INDEX vertex = mip.mmpi_auwMipToMdl[i];
    FLOAT3D point;
    model.UnpackVertex(first, vertex, point);
    if (first != next && fraction > 0) {
      FLOAT3D other;
      model.UnpackVertex(next, vertex, other);
      point += (other - point) * fraction;
    }
    points[i] = point * rotation + placement.pl_PositionVector;
  }

  INDEX start = 0;
  for (INDEX i = 0; i < mip.mmpi_MappingSurfaces.Count(); ++i) {
    const auto& surface = mip.mmpi_MappingSurfaces[i];
    const INDEX count = surface.ms_ctSrfEl;
    if (count < 0 || count > mip.mmpi_aiElements.Count() - start || count % 3 != 0) break;
    if (count > 0 && count / 3 <= trianglesLeft && VisibleSurface(surface, model.mo_ColorMask)) {
      const bool alphaTest = surface.ms_sttTranslucencyType == STT_TRANSPARENT;
      auto* const batches = ModelSurfaces(scene, texture->GetName(), alphaTest);
      if (!batches) {
        start += count;
        continue;
      }
      auto* const material = batches->front().material;
      std::size_t batch = std::find_if(batches->begin(), batches->end(), [](const DrawSurface& item) {
        return item.mesh.size() < ModelVerticesPerBatch;
      }) - batches->begin();
      for (INDEX element = start; element < start + count; ++element) {
        if (batch == batches->size()) {
          batches->push_back({material, {}, {}, alphaTest});
          batches->back().mesh.reserve(ModelVerticesPerBatch);
        }
        auto& vertices = (*batches)[batch].mesh;
        const INDEX srf = mip.mmpi_aiElements[element];
        const INDEX vertex = mip.mmpi_auwSrfToMip[srf];
        const auto& uv = mip.mmpi_avmexTexCoord[srf];
        vertices.push_back({points[vertex], uv(1), uv(2)});
        if (vertices.size() == ModelVerticesPerBatch) ++batch;
      }
      trianglesLeft -= count / 3;
    }
    start += count;
  }
}

void RuntimeModels::AppendModelTree(CModelObject& model, const CPlacement3D& placement,
                                    RoomScene& scene, INDEX& trianglesLeft, unsigned depth, const FLOAT* mipFactor,
                                    INDEX coarser, bool requireBody)
{
  const auto* data = model.GetData();
  if (!data || data->md_MipCt < 1 || (mipFactor && !model.IsModelVisible(*mipFactor))) return;
  const INDEX previous = trianglesLeft;
  AppendModel(model, placement, ModelMip(model, *data, mipFactor, coarser), scene, trianglesLeft);
  if (depth == 4 || trianglesLeft == 0 || (requireBody && trianglesLeft == previous)) return;
  FOREACHINLIST(CAttachmentModelObject, amo_lnInMain, model.mo_lhAttachments, attachment) {
    auto attached = model.GetAttachmentPlacement(*attachment);
    attached.RelativeToAbsoluteSmooth(placement);
    AppendModelTree(attachment->amo_moModelObject, attached, scene, trianglesLeft, depth + 1, mipFactor,
                    coarser, requireBody);
  }
}

unsigned RuntimeModels::ProjectViewModel(GSGLOBAL* gs, CPlayer& player, RoomScene& scene,
                                         INDEX& activeWeapon)
{
  if (!player.m_penWeapons || player.m_penCamera || player.m_iViewState != PVT_PLAYEREYES) return 0;
  auto& weapons = static_cast<CPlayerWeapons&>(*player.m_penWeapons);
  if (weapons.m_iCurrentWeapon != activeWeapon) {
    dmaKit_wait_fast();
    for (const auto& material : scene.materials) gsKit_TexManager_free(gs, &material->texture);
    scene.models.clear();
    scene.materials.clear();
    activeWeapon = weapons.m_iCurrentWeapon;
  }
  ClearModelVertices(scene);
  CPlacement3D placement;
  FLOAT fov, clip;
  if (!weapons.GetFirstPersonModelPlacement(FALSE, placement, fov, clip)) return 0;
  weapons.ControlFlareAttachment();
  if (activeWeapon == WEAPON_MINIGUN) weapons.RotateMinigun();
  INDEX trianglesLeft = MaxModelTriangles;
  AppendModelTree(weapons.m_moWeapon, placement, scene, trianglesLeft, 0, nullptr);
  CPlacement3D second;
  FLOAT secondFov, secondClip;
  if (weapons.GetFirstPersonModelPlacement(TRUE, second, secondFov, secondClip)) {
    AppendModelTree(weapons.m_moWeaponSecond, second, scene, trianglesLeft, 0, nullptr);
  }

  const float tangent = std::tan(Clamp(fov, 1.0f, 160.0f) * 3.14159265f / 360.0f);
  const CameraTransform camera{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, -1},
                               gs->Width * 0.5f / tangent};
  return ProjectModelSurfaces(gs, camera, scene, RoomDepth::ViewModel, Max(0.02f, clip));
}
