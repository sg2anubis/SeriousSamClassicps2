#include <Engine/StdH.h>
#include <Engine/Base/Stream.h>
#include <Engine/Models/ModelData.h>
#include <Engine/Models/Model_internal.h>
#include <Engine/Templates/StaticArray.cpp>

#include "room_model.h"

// The GS viewer uses the engine's decoded model data and draws triangle lists.
INDEX mdl_bFineQuality = TRUE;
INDEX mdl_bCreateStrips = FALSE;

RoomModelPlacement ReadRoomModelPlacement_t(CTStream& stream, ULONG id,
                                            const FLOAT3D& position,
                                            const FLOATmatrix3D& rotation)
{
  RoomModelPlacement model{id, {}, {}, position, rotation, {1, 1, 1}, 0};
  stream >> model.filename;
  CAnimObject animation;
  animation.Read_t(&stream);
  if (stream.PeekID_t() == CChunkID("MODT")) {
    stream.GetID_t();
    COLOR blend;
    stream >> blend;
  }
  ULONG patchMask;
  stream >> patchMask >> model.stretch >> model.colorMask;
  if (stream.PeekID_t() == CChunkID("MTEX")) stream.GetID_t();
  stream >> model.texture;
  if (model.filename == "" || model.texture == "") throw "selected model has no saved base texture";
  return model;
}

std::vector<RoomVertex> ReadRoomModelMesh_t(const RoomModelPlacement& placement)
{
  CTFileStream stream;
  stream.Open_t(placement.filename);
  CModelData model;
  model.Read_t(&stream);
  if (model.md_MipCt < 1 || model.md_FramesCt < 1
      || (model.md_Flags & (MF_FACE_FORWARD | MF_HALF_FACE_FORWARD))) {
    throw "selected model does not have a static mesh for the room viewer";
  }

  const auto& mip = model.md_MipInfos[0];
  const bool compressed16 = (model.md_Flags & MF_COMPRESSED_16BIT) != 0;
  const FLOAT3D stretch(model.md_Stretch(1) * placement.stretch(1),
                        model.md_Stretch(2) * placement.stretch(2),
                        model.md_Stretch(3) * placement.stretch(3));
  const ModelFrameVertex8* frame8 = compressed16 ? nullptr : model.GetFrameVertices8(0);
  std::vector<FLOAT3D> worldPoints(model.md_VerticesCt);
  for (INDEX vertex = 0; vertex < model.md_VerticesCt; ++vertex) {
    FLOAT3D local;
    for (int axis = 1; axis <= 3; ++axis) {
      const float packed = compressed16 ? model.md_FrameVertices16[vertex].mfv_SWPoint(axis)
                                        : frame8[vertex].mfv_SBPoint(axis);
      local(axis) = (packed - model.md_vCompressedCenter(axis)) * stretch(axis);
    }
    worldPoints[vertex] = local * placement.rotation + placement.position;
  }
  std::vector<RoomVertex> mesh;
  INDEX start = 0;
  for (INDEX i = 0; i < mip.mmpi_MappingSurfaces.Count(); ++i) {
    const auto& surface = mip.mmpi_MappingSurfaces[i];
    if (surface.ms_ctSrfEl < 0 || surface.ms_ctSrfEl > mip.mmpi_aiElements.Count() - start) {
      throw "invalid model surface range";
    }
    const INDEX end = start + surface.ms_ctSrfEl;
    if (surface.ms_sttTranslucencyType == STT_OPAQUE
        && (surface.ms_ulRenderingFlags & SRF_DIFFUSE) && !(surface.ms_ulRenderingFlags & SRF_INVISIBLE)
        && (placement.colorMask & surface.ms_ulOnColor) && !(placement.colorMask & surface.ms_ulOffColor)) {
      for (INDEX element = start; element < end; ++element) {
        const INDEX srf = mip.mmpi_aiElements[element];
        const INDEX vertex = mip.mmpi_auwMipToMdl[mip.mmpi_auwSrfToMip[srf]];
        const auto& uv = mip.mmpi_avmexTexCoord[srf];
        mesh.push_back({worldPoints[vertex], uv(1), uv(2)});
      }
    }
    start = end;
  }
  if (mesh.empty()) throw "selected model has no opaque textured triangles";
  return mesh;
}
