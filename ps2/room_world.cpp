#include <Engine/StdH.h>
#include <Engine/Base/Stream.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/Entities/Entity.h>
#include <Engine/Math/Placement.h>
#include <Engine/Templates/BSP.h>
#include <Engine/Templates/DynamicArray.cpp>

#include <algorithm>

#include "room_world.h"

namespace {

struct SavedPlacement {
  ULONG id;
  CPlacement3D placement;
};

void ReadInfo_t(CTStream& stream, CTString& name)
{
  stream.ExpectID_t("WLIF");
  if (stream.PeekID_t() == CChunkID("DTRS")) stream.GetID_t();
  ULONG flags;
  CTString description;
  stream >> name >> flags >> description;
}

} // namespace

void RoomWorld::Read_t(const CTFileName& path, const std::vector<ULONG>& modelIds)
{
  CTFileStream stream;
  stream.Open_t(path);
  if (stream.PeekID_t() == CChunkID("BUIV")) {
    stream.GetID_t();
    INDEX build;
    stream >> build;
  }
  stream.ExpectID_t("WRLD");
  ReadInfo_t(stream, name);
  stream.DictionaryReadBegin_t();
  brushes.Read_t(&stream);
  stream.DictionaryReadEnd_t();
  ReadPlacements_t(stream, modelIds);
}

void RoomWorld::ReadPlacements_t(CTStream& stream, const std::vector<ULONG>& modelIds)
{
  // The current WSTA format stores all entity placements, then sized ENT4 records.
  // Only the brush render header is needed to place this viewer's geometry.
  stream.DictionaryReadBegin_t();
  stream.ExpectID_t("WSTA");
  INDEX version;
  stream >> version;
  if (version != 9) throw "room viewer requires world state version 9";

  CTString stateName;
  ReadInfo_t(stream, stateName);
  stream >> backgroundColor;
  if (stream.PeekID_t() == CChunkID("NFID")) {
    stream.GetID_t();
    ULONG nextId;
    stream >> nextId;
  }
  stream.ExpectID_t("BGVW");
  INDEX backgroundViewerId;
  stream >> backgroundViewerId;
  stream.ExpectID_t("BRDP");
  CTString backdrop;
  for (int i = 0; i < 3; ++i) stream >> backdrop;
  for (int i = 0; i < 12; ++i) {
    FLOAT value;
    stream >> value;
  }
  stream.ExpectID_t("BDRO");
  stream >> backdrop;
  stream.ExpectID_t("VWPS");
  CPlacement3D editorCamera;
  FLOAT distance;
  stream >> editorCamera >> distance;
  if (stream.PeekID_t() == CChunkID("TBPS")) {
    stream.GetID_t();
    stream >> editorCamera >> distance;
  }

  stream.ExpectID_t("ENs2");
  INDEX count;
  stream >> count;
  const SLONG minimumEntityBytes = 2 * sizeof(ULONG) + 6 * sizeof(FLOAT);
  if (count < 0 || count > (stream.GetStreamSize() - stream.GetPos_t()) / minimumEntityBytes) {
    throw "invalid world entity placement count";
  }
  std::vector<SavedPlacement> saved(count);
  for (auto& entry : saved) {
    CTFileName classFile;
    stream >> entry.id >> classFile >> entry.placement;
  }

  transforms.resize(brushes.ba_abrBrushes.Count());
  constexpr SLONG renderHeaderBytes = 5 * sizeof(ULONG) + sizeof(FLOATmatrix3D);
  for (const auto& entry : saved) {
    stream.ExpectID_t("ENT4");
    ULONG id;
    SLONG bytes;
    stream >> id >> bytes;
    const SLONG start = stream.GetPos_t();
    if (id != entry.id || bytes < renderHeaderBytes || bytes > stream.GetStreamSize() - start) {
      throw "invalid world entity render record";
    }
    ULONG type;
    stream >> type;
    const bool brushEntity = type == CEntity::RT_BRUSH || type == CEntity::RT_FIELDBRUSH;
    const bool backgroundEntity = backgroundViewerId != -1 && id == static_cast<ULONG>(backgroundViewerId);
    const bool selectedModel = std::find(modelIds.begin(), modelIds.end(), id) != modelIds.end();
    if (selectedModel && type != CEntity::RT_MODEL) throw "selected entity is not a rendered model";
    if (brushEntity || backgroundEntity || selectedModel) {
      stream.SetPos_t(start + 4 * sizeof(ULONG));
      ULONG flags;
      FLOATmatrix3D rotation;
      stream >> flags >> rotation;
      const RoomBrushTransform transform{entry.placement.pl_PositionVector, rotation, flags, true};
      if (backgroundEntity) backgroundViewer = transform;
      if (brushEntity) {
        if (bytes < renderHeaderBytes + static_cast<SLONG>(sizeof(INDEX))) {
          throw "truncated world brush placement record";
        }
        INDEX brush;
        stream >> brush;
        if (brush < 0 || brush >= brushes.ba_abrBrushes.Count()) throw "invalid world brush index";
        transforms[brush] = transform;
      }
      if (selectedModel) {
        models.push_back(ReadRoomModelPlacement_t(stream, id, transform.position, rotation));
        if (stream.GetPos_t() > start + bytes) throw "truncated placed model data";
      }
    }
    stream.SetPos_t(start + bytes);
  }
  stream.DictionaryReadEnd_t();
  if (models.size() != modelIds.size()) throw "one or more selected model IDs are absent from this world";
}

const RoomBrushTransform& RoomWorld::Transform_t(const CBrushSector& sector)
{
  const INDEX index = brushes.ba_abrBrushes.Index(sector.bsc_pbmBrushMip->bm_pbrBrush);
  if (!transforms[index].placed) throw "selected room has no saved brush placement";
  return transforms[index];
}

std::vector<INDEX> RoomWorld::BackgroundSectors()
{
  std::vector<INDEX> sectors;
  if (!backgroundViewer.placed) return sectors;
  const DOUBLE3D eye = FLOATtoDOUBLE(backgroundViewer.position);
  for (INDEX i = 0; i < brushes.ba_apbsc.Count(); ++i) {
    const auto& sector = *brushes.ba_apbsc[i];
    CBrush3D* const brush = sector.bsc_pbmBrushMip->bm_pbrBrush;
    const auto& transform = transforms[brushes.ba_abrBrushes.Index(brush)];
    if (!transform.placed || !(transform.flags & ENF_BACKGROUND)
        || (transform.flags & (ENF_DELETED | ENF_HIDDEN))
        || sector.bsc_pbmBrushMip != brush->GetFirstMip()
        || !(sector.bsc_ulTempFlags & BSCTF_PRELOADEDBSP)) continue;
    if (sector.bsc_bspBSPTree.TestSphere(eye, 0.01) >= 0) sectors.push_back(i);
  }
  return sectors;
}
