#include <Engine/StdH.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/FileSystem.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Timer.h>
#include <Engine/Base/Unzip.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/Brushes/BrushArchive.h>
#include <Engine/Graphics/Texture.h>
#include <Engine/Templates/DynamicArray.cpp>
#include <Engine/Templates/StaticArray.cpp>

#include <sifrpc.h>
#include <sio.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <gsInline.h>
#include <unistd.h>
#include <cmath>
#include <cstdarg>
#include <memory>
#include <vector>

namespace {

struct TextureReference {
  const CBrushPolygonTexture* layer;
  CTFileName filename;
};
std::vector<TextureReference> textureReferences;

void Trace(const char* format, ...)
{
  char line[256];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  sio_puts(line);
}

void ReadRoomArchive(CBrushArchive& archive)
{
  UNZIPAddArchive(_fnmApplicationPath + "1_00c.gro");
  UNZIPReadDirectoriesReverse_t();
  CTFileStream stream;
  stream.Open_t(CTFILENAME("Levels\\TechTest.wld"));
  if (stream.PeekID_t() == CChunkID("BUIV")) {
    stream.GetID_t();
    INDEX version;
    stream >> version;
  }
  stream.ExpectID_t("WRLD");
  if (stream.PeekID_t() == CChunkID("WLIF")) {
    stream.GetID_t();
    if (stream.PeekID_t() == CChunkID("DTRS")) stream.GetID_t();
    CTString name, description;
    ULONG flags;
    stream >> name >> flags >> description;
    Trace("SSPS2 ROOM: %s", static_cast<const char*>(name));
  }
  stream.DictionaryReadBegin_t();
  archive.Read_t(&stream);
  stream.DictionaryReadEnd_t();
}

struct RoomView {
  long sector;
  float x, y, z, yaw, pitch;
};

struct CameraVertex {
  float x, y, z, s, t;
};

struct DrawSurface {
  CTFileName filename;
  GSTEXTURE texture{};
  float mexWidth = 1.0f;
  float mexHeight = 1.0f;
  std::vector<GSPRIMSTQPOINT> vertices;
};

constexpr float Near = 0.12f;
constexpr float HorizontalHalfTangent = 0.84f;
constexpr unsigned MaxTextureSide = 128;
alignas(128) u32 uploadPixels[MaxTextureSide * MaxTextureSide];

RoomView GetView()
{
  RoomView view{3, -185.0f, 6.0f, 25.0f, 83.0f, -5.0f};
  const CTString path = _fnmApplicationPath + "room-view.txt";
  if (FILE* file = fopen(path, "r")) {
    int fields = fscanf(file, "%ld %f %f %f %f %f",
                        &view.sector, &view.x, &view.y, &view.z, &view.yaw, &view.pitch);
    fclose(file);
    if (fields != 6 || !std::isfinite(view.x) || !std::isfinite(view.y)
        || !std::isfinite(view.z) || !std::isfinite(view.yaw) || !std::isfinite(view.pitch)) {
      throw "expected sector x y z yaw pitch in room-view.txt";
    }
  }
  return view;
}

const CTFileName* FindTexture(const CBrushPolygonTexture& layer)
{
  for (const auto& entry : textureReferences) {
    if (entry.layer == &layer) return &entry.filename;
  }
  return nullptr;
}

void UploadSurface(GSGLOBAL* gs, DrawSurface& surface)
{
  CTFileStream source;
  source.Open_t(surface.filename);
  source.ExpectID_t("TVER");
  INDEX version;
  source >> version;
  if (version != 4) throw "room texture requires version 4";
  source.ExpectID_t("TDAT");
  CTextureDiskInfo info{};
  ReadTextureDiskInfo_t(source, version, info);
  if (info.firstMip < 0 || info.firstMip >= 24 || info.frameCount < 1
      || info.width <= 0 || info.height <= 0) {
    throw "invalid room texture dimensions or frame count";
  }
  const unsigned width = info.width >> info.firstMip;
  const unsigned height = info.height >> info.firstMip;
  if (!width || !height || width > 1024 || height > 1024
      || (width & (width - 1)) || (height & (height - 1))) {
    throw "unsupported room texture size";
  }
  source.ExpectID_t("FRMS");
  std::vector<ULONG> rgba(width * height);
  ReadTextureV4Pixels_t(source, rgba.data(), width * height, info.flags & TEX_ALPHACHANNEL);

  auto& texture = surface.texture;
  surface.mexWidth = info.width;
  surface.mexHeight = info.height;
  texture.Width = Min(width, MaxTextureSide);
  texture.Height = Min(height, MaxTextureSide);
  texture.PSM = GS_PSM_CT32;
  texture.Filter = GS_FILTER_LINEAR;
  const unsigned stepX = width / texture.Width;
  const unsigned stepY = height / texture.Height;
  for (unsigned y = 0; y < texture.Height; ++y) {
    for (unsigned x = 0; x < texture.Width; ++x) {
      uploadPixels[y * texture.Width + x] = (rgba[y * stepY * width + x * stepX] & 0x00ffffffu)
                                            | 0x80000000u;
    }
  }
  texture.Mem = uploadPixels;
  const u32 bytes = gsKit_texture_size(texture.Width, texture.Height, texture.PSM);
  texture.Vram = gsKit_vram_alloc(gs, bytes, GSKIT_ALLOC_USERBUFFER);
  if (texture.Vram == GSKIT_ALLOC_ERROR) throw "room textures exceed the GS memory budget";
  gsKit_texture_upload(gs, &texture);
  texture.Mem = nullptr;
  Trace("SSPS2 ROOM: texture %s %ux%u", static_cast<const char*>(surface.filename),
        static_cast<unsigned>(texture.Width), static_cast<unsigned>(texture.Height));
}

float ClipDistance(const CameraVertex& v, int plane, float verticalHalfTangent)
{
  switch (plane) {
    case 0: return v.z - Near;
    case 1: return v.z * HorizontalHalfTangent + v.x;
    case 2: return v.z * HorizontalHalfTangent - v.x;
    case 3: return v.z * verticalHalfTangent + v.y;
    default: return v.z * verticalHalfTangent - v.y;
  }
}

CameraVertex Interpolate(const CameraVertex& a, const CameraVertex& b, float t)
{
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
          a.s + (b.s - a.s) * t, a.t + (b.t - a.t) * t};
}

int ClipTriangle(CameraVertex* vertices, float verticalHalfTangent)
{
  int count = 3;
  for (int plane = 0; plane < 5 && count; ++plane) {
    CameraVertex output[8];
    int used = 0;
    CameraVertex last = vertices[count - 1];
    float previous = ClipDistance(last, plane, verticalHalfTangent);
    for (int i = 0; i < count; ++i) {
      const CameraVertex current = vertices[i];
      const float distance = ClipDistance(current, plane, verticalHalfTangent);
      if ((distance >= 0) != (previous >= 0)) {
        output[used++] = Interpolate(last, current, previous / (previous - distance));
      }
      if (distance >= 0) output[used++] = current;
      last = current;
      previous = distance;
    }
    for (int i = 0; i < used; ++i) vertices[i] = output[i];
    count = used;
  }
  return count;
}

void DrawRoom(CBrushArchive& archive, const RoomView& view)
{
  if (view.sector < 0 || view.sector >= archive.ba_apbsc.Count()) throw "invalid TechTest sector";
  CBrushSector& room = *archive.ba_apbsc[view.sector];
  GSGLOBAL* const gs = gsKit_init_global();
  if (!gs) throw "could not allocate GS state";
  const std::unique_ptr<GSGLOBAL, decltype(&gsKit_deinit_global)> context(
      gs, gsKit_deinit_global);
  gs->PSM = GS_PSM_CT16;
  gs->PSMZ = GS_PSMZ_16;
  gs->ZBuffering = GS_SETTING_ON;
  gs->PrimAlphaEnable = GS_SETTING_OFF;
  dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
              D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
  dmaKit_chan_init(DMA_CHANNEL_GIF);
  gsKit_init_screen(gs);
  gsKit_mode_switch(gs, GS_ONESHOT);
  gsKit_set_test(gs, GS_ATEST_OFF);
  gsKit_set_test(gs, GS_ZTEST_ON);
  gsKit_set_clamp(gs, GS_CMODE_REPEAT);

  const float yaw = view.yaw * (3.14159265f / 180.0f);
  const float pitch = view.pitch * (3.14159265f / 180.0f);
  const FLOAT3D eye(view.x, view.y, view.z);
  const FLOAT3D right(cosf(yaw), 0, sinf(yaw));
  const FLOAT3D up(-sinf(yaw) * sinf(pitch), cosf(pitch), cosf(yaw) * sinf(pitch));
  const FLOAT3D forward(sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch));
  const float focal = (gs->Width * 0.5f) / HorizontalHalfTangent;
  const float verticalHalfTangent = (gs->Height * 0.5f) / focal;
  std::vector<DrawSurface> surfaces;
  unsigned triangles = 0;

  FOREACHINSTATICARRAY(room.bsc_abpoPolygons, CBrushPolygon, polygon) {
    if (polygon->bpo_ulFlags & (BPOF_INVISIBLE | BPOF_PORTAL)) continue;
    const CBrushPolygonTexture& layer = polygon->bpo_abptTextures[0];
    const auto* name = FindTexture(layer);
    if (!name) continue;
    CMappingVectors basis;
    basis.FromPlane_DOUBLE(polygon->bpo_pbplPlane->GetPreciseRelative());
    DrawSurface* surface = nullptr;
    for (INDEX element = 0; element + 2 < polygon->bpo_aiTriangleElements.Count(); element += 3) {
      CameraVertex vertices[8];
      for (int i = 0; i < 3; ++i) {
        const INDEX index = polygon->bpo_aiTriangleElements[element + i];
        const FLOAT3D point = DOUBLEtoFLOAT(polygon->bpo_apbvxTriangleVertices[index]->GetPreciseRelative());
        const FLOAT3D offset = point - eye;
        MEX2D uv;
        layer.GetMapping().GetTextureCoordinates(basis, point, uv);
        vertices[i] = {offset % right, offset % up, offset % forward,
                       static_cast<float>(uv(1)), static_cast<float>(uv(2))};
      }
      const int count = ClipTriangle(vertices, verticalHalfTangent);
      if (count < 3) continue;
      if (!surface) {
        for (auto& candidate : surfaces) {
          if (*name == candidate.filename) { surface = &candidate; break; }
        }
        if (!surface) {
          surfaces.emplace_back();
          surface = &surfaces.back();
          surface->filename = *name;
          Trace("SSPS2 ROOM: reading %s", static_cast<const char*>(surface->filename));
          UploadSurface(gs, *surface);
        }
      }
      GSPRIMSTQPOINT projected[8];
      for (int i = 0; i < count; ++i) {
        const auto& v = vertices[i];
        const float q = 1.0f / v.z;
        const float x = gs->Width * 0.5f + focal * v.x * q;
        const float y = gs->Height * 0.5f - focal * v.y * q;
        const int depth = 1 + static_cast<int>(Clamp(Near * q, 0.0f, 1.0f) * 65534.0f);
        projected[i].xyz2 = vertex_to_XYZ2(gs, x, y, depth);
        projected[i].rgbaq = color_to_RGBAQ(0x80, 0x80, 0x80, 0x80, q);
        projected[i].stq = vertex_to_STQ(v.s * q / surface->mexWidth, v.t * q / surface->mexHeight);
      }
      for (int i = 1; i + 1 < count; ++i) {
        surface->vertices.push_back(projected[0]);
        surface->vertices.push_back(projected[i]);
        surface->vertices.push_back(projected[i + 1]);
        ++triangles;
      }
    }
  }

  if (!triangles) throw "the TechTest camera has no visible textured triangles";
  for (int frame = 0; frame < 180; ++frame) {
    gsKit_clear(gs, GS_SETREG_RGBAQ(16, 18, 23, 0x80, 0));
    for (auto& surface : surfaces) {
      gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &surface.texture,
          surface.vertices.size(), surface.vertices.data());
    }
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    if (frame == 0) Trace("SSPS2 ROOM: presenting TechTest sector %ld, %u triangles, %lu textures",
                          view.sector, triangles, static_cast<unsigned long>(surfaces.size()));
  }
  gsKit_finish();
  Trace("SSPS2 ROOM: rendered 180 frames");
}

} // namespace

void PS2RememberRoomTexture(const CBrushPolygonTexture& layer, const CTFileName& filename)
{
  if (filename != "") textureReferences.push_back({&layer, filename});
}

int main(int argc, char** argv)
{
  sceSifInitRpc(0);
  sio_init(115200, 0, 0, 0, 0);
  _pFileSystem = CFileSystem::GetInstance(argc > 0 ? argv[0] : nullptr, "serioussam");
  char root[MAX_PATH];
  _pFileSystem->GetUserDirectory(root, sizeof(root));
  _fnmApplicationPath = CTString(root);
  _fnmUserDir = _fnmApplicationPath;
  CTStream::EnableStreamHandling();
  int result = 0;
  try {
    CTimer timer(FALSE);
    _pTimer = &timer;
    CBrushArchive archive;
    ReadRoomArchive(archive);
    Trace("SSPS2 ROOM: archive loaded, %ld brushes and %lu texture references",
          static_cast<long>(archive.ba_abrBrushes.Count()),
          static_cast<unsigned long>(textureReferences.size()));
    DrawRoom(archive, GetView());
  } catch (const char* error) {
    Trace("SSPS2 ROOM: FAIL, %s", error);
    result = 1;
  }
  _pTimer = nullptr;
  textureReferences.clear();
  CTStream::DisableStreamHandling();
  delete _pFileSystem;
  _pFileSystem = nullptr;
  return result;
}
