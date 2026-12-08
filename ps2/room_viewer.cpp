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
#include <libpad.h>
#include <loadfile.h>
#include <unistd.h>
#include <algorithm>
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

struct RoomVertex {
  FLOAT3D point;
  float s, t;
};

struct DrawSurface {
  CTFileName filename;
  GSTEXTURE texture{};
  float mexWidth = 1.0f;
  float mexHeight = 1.0f;
  std::vector<RoomVertex> mesh;
  std::vector<GSPRIMSTQPOINT> vertices;
};

constexpr float Near = 0.12f;
constexpr float DegreesToRadians = 3.14159265f / 180.0f;
constexpr float HorizontalHalfTangent = 0.84f;
constexpr unsigned MaxTextureSide = 128;
alignas(128) u32 uploadPixels[MaxTextureSide * MaxTextureSide];

enum class RoomMode { Still, Pad, Script };

RoomMode GetMode()
{
  const CTString path = _fnmApplicationPath + "room-mode.txt";
  FILE* file = fopen(path, "r");
  if (!file) return RoomMode::Still;
  char mode[16];
  const int fields = fscanf(file, "%15s", mode);
  fclose(file);
  if (fields == 1 && strcmp(mode, "pad") == 0) return RoomMode::Pad;
  if (fields == 1 && strcmp(mode, "script") == 0) return RoomMode::Script;
  throw "expected pad or script in room-mode.txt";
}

struct RoomInput {
  float forward = 0, strafe = 0, turn = 0, look = 0;
  bool exit = false;
};

class RoomPad {
public:
  explicit RoomPad(bool enabled)
  {
    if (!enabled) return;
    if (SifLoadModule("rom0:SIO2MAN", 0, nullptr) < 0
        || SifLoadModule("rom0:PADMAN", 0, nullptr) < 0 || padInit(0) <= 0) {
      throw "could not initialize the PS2 pad";
    }
    if (padPortOpen(0, 0, buffer) != 1) {
      padEnd();
      throw "could not open PS2 pad port 1";
    }
    open = true;
  }

  ~RoomPad()
  {
    if (!open) return;
    padPortClose(0, 0);
    padEnd();
  }

  RoomInput Read()
  {
    RoomInput input;
    const int state = padGetState(0, 0);
    if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) {
      if (state == PAD_STATE_DISCONN) analogRequested = false;
      return input;
    }
    if (state == PAD_STATE_STABLE && !analogRequested) {
      if (padInfoMode(0, 0, PAD_MODECURID, 0) == PAD_TYPE_DUALSHOCK) {
        analogRequested = true;
      } else {
        analogRequested = padSetMainMode(0, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK) == 1;
      }
    }
    padButtonStatus buttons{};
    if (!padRead(0, 0, &buttons)) return input;
    const unsigned pressed = ~buttons.btns;
    input.forward = static_cast<float>(!!(pressed & PAD_UP) - !!(pressed & PAD_DOWN));
    input.turn = static_cast<float>(!!(pressed & PAD_RIGHT) - !!(pressed & PAD_LEFT));
    input.strafe = static_cast<float>(!!(pressed & PAD_R1) - !!(pressed & PAD_L1));
    if ((buttons.mode & 0xf0) == 0x70) {
      input.forward += -Axis(buttons.ljoy_v);
      input.strafe += Axis(buttons.ljoy_h);
      input.turn += Axis(buttons.rjoy_h);
      input.look = -Axis(buttons.rjoy_v);
    }
    input.exit = (pressed & PAD_START) != 0;
    return input;
  }

private:
  static float Axis(unsigned raw)
  {
    const int value = static_cast<int>(raw) - 128;
    if (abs(value) <= 20) return 0;
    return static_cast<float>(value - (value < 0 ? -20 : 20)) / 108.0f;
  }

  alignas(64) unsigned char buffer[256]{};
  bool open = false;
  bool analogRequested = false;
};

bool InsideRoom(const CBrushSector& room, float x, float y, float z)
{
  constexpr double Radius = 0.28;
  return room.bsc_bspBSPTree.TestSphere(DOUBLE3D(x, y, z), Radius) > 0;
}

bool MoveView(const CBrushSector& room, RoomView& view, const RoomInput& input)
{
  view.yaw = remainderf(view.yaw + Clamp(input.turn, -1.0f, 1.0f) * 1.6f, 360.0f);
  view.pitch = Clamp(view.pitch + input.look * 1.2f, -80.0f, 80.0f);
  const float forward = Clamp(input.forward, -1.0f, 1.0f);
  const float strafe = Clamp(input.strafe, -1.0f, 1.0f);
  if (forward == 0 && strafe == 0) return true;
  const float speed = 0.095f / Max(1.0f, sqrtf(forward * forward + strafe * strafe));
  const float yaw = view.yaw * DegreesToRadians;
  const float dx = speed * (forward * sinf(yaw) + strafe * cosf(yaw));
  const float dz = speed * (strafe * sinf(yaw) - forward * cosf(yaw));
  if (InsideRoom(room, view.x + dx, view.y, view.z + dz)) {
    view.x += dx;
    view.z += dz;
    return true;
  }
  // Try each axis so diagonal input can slide along the room boundary.
  if (InsideRoom(room, view.x + dx, view.y, view.z)) view.x += dx;
  if (InsideRoom(room, view.x, view.y, view.z + dz)) view.z += dz;
  return false;
}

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

std::vector<DrawSurface> LoadSurfaces(GSGLOBAL* gs, CBrushSector& room)
{
  std::vector<DrawSurface> surfaces;
  FOREACHINSTATICARRAY(room.bsc_abpoPolygons, CBrushPolygon, polygon) {
    if (polygon->bpo_ulFlags & (BPOF_INVISIBLE | BPOF_PORTAL)
        || polygon->bpo_aiTriangleElements.Count() < 3) continue;
    const CBrushPolygonTexture& layer = polygon->bpo_abptTextures[0];
    const auto* name = FindTexture(layer);
    if (!name) continue;
    CMappingVectors basis;
    basis.FromPlane_DOUBLE(polygon->bpo_pbplPlane->GetPreciseRelative());
    auto surface = std::find_if(surfaces.begin(), surfaces.end(),
                                [&](const DrawSurface& s) { return s.filename == *name; });
    if (surface == surfaces.end()) {
      surfaces.emplace_back();
      surface = surfaces.end() - 1;
      surface->filename = *name;
      UploadSurface(gs, *surface);
    }
    for (INDEX element = 0; element + 2 < polygon->bpo_aiTriangleElements.Count(); element += 3) {
      for (int i = 0; i < 3; ++i) {
        const INDEX index = polygon->bpo_aiTriangleElements[element + i];
        const FLOAT3D point = DOUBLEtoFLOAT(polygon->bpo_apbvxTriangleVertices[index]->GetPreciseRelative());
        MEX2D uv;
        layer.GetMapping().GetTextureCoordinates(basis, point, uv);
        surface->mesh.push_back({point, static_cast<float>(uv(1)), static_cast<float>(uv(2))});
      }
    }
  }
  return surfaces;
}

unsigned ProjectRoom(GSGLOBAL* gs, const RoomView& view, std::vector<DrawSurface>& surfaces)
{
  const float yaw = view.yaw * DegreesToRadians;
  const float pitch = view.pitch * DegreesToRadians;
  const FLOAT3D eye(view.x, view.y, view.z);
  const FLOAT3D right(cosf(yaw), 0, sinf(yaw));
  const FLOAT3D up(-sinf(yaw) * sinf(pitch), cosf(pitch), cosf(yaw) * sinf(pitch));
  const FLOAT3D forward(sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch));
  const float focal = (gs->Width * 0.5f) / HorizontalHalfTangent;
  const float verticalHalfTangent = (gs->Height * 0.5f) / focal;
  unsigned triangles = 0;
  for (auto& surface : surfaces) {
    surface.vertices.clear();
    for (size_t element = 0; element < surface.mesh.size(); element += 3) {
      CameraVertex vertices[8];
      for (int i = 0; i < 3; ++i) {
        const auto& vertex = surface.mesh[element + i];
        const FLOAT3D offset = vertex.point - eye;
        vertices[i] = {offset % right, offset % up, offset % forward,
                       vertex.s, vertex.t};
      }
      const int count = ClipTriangle(vertices, verticalHalfTangent);
      if (count < 3) continue;
      GSPRIMSTQPOINT projected[8];
      for (int i = 0; i < count; ++i) {
        const auto& v = vertices[i];
        const float q = 1.0f / v.z;
        const float x = gs->Width * 0.5f + focal * v.x * q;
        const float y = gs->Height * 0.5f - focal * v.y * q;
        const int depth = 1 + static_cast<int>(Clamp(Near * q, 0.0f, 1.0f) * 65534.0f);
        projected[i].xyz2 = vertex_to_XYZ2(gs, x, y, depth);
        projected[i].rgbaq = color_to_RGBAQ(0x80, 0x80, 0x80, 0x80, q);
        projected[i].stq = vertex_to_STQ(v.s * q / surface.mexWidth, v.t * q / surface.mexHeight);
      }
      for (int i = 1; i + 1 < count; ++i) {
        surface.vertices.push_back(projected[0]);
        surface.vertices.push_back(projected[i]);
        surface.vertices.push_back(projected[i + 1]);
        ++triangles;
      }
    }
  }
  return triangles;
}

void DrawRoom(CBrushArchive& archive, RoomView view, RoomMode mode)
{
  if (view.sector < 0 || view.sector >= archive.ba_apbsc.Count()) throw "invalid TechTest sector";
  CBrushSector& room = *archive.ba_apbsc[view.sector];
  if (mode != RoomMode::Still && (!(room.bsc_ulTempFlags & BSCTF_PRELOADEDBSP)
      || !InsideRoom(room, view.x, view.y, view.z))) {
    throw "walking camera must start inside a sector with a saved BSP";
  }
  RoomPad pad(mode == RoomMode::Pad);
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
  auto surfaces = LoadSurfaces(gs, room);
  unsigned triangles = ProjectRoom(gs, view, surfaces);
  if (!triangles) throw "the TechTest camera has no visible textured triangles";
  const RoomView start = view;
  unsigned blocked = 0;
  const int frames = mode == RoomMode::Script ? 420 : 180;
  for (int frame = 0; mode == RoomMode::Pad || frame < frames; ++frame) {
    RoomInput input;
    if (mode == RoomMode::Pad) input = pad.Read();
    if (mode == RoomMode::Script && frame >= 45 && frame < 300) input.forward = -1;
    if (mode == RoomMode::Script && frame >= 300 && frame < 350) {
      input.forward = 0.8f;
      input.turn = 1;
    }
    if (input.exit) break;
    if (input.forward || input.strafe || input.turn || input.look) {
      if (!MoveView(room, view, input)) ++blocked;
      triangles = ProjectRoom(gs, view, surfaces);
    }
    gsKit_clear(gs, GS_SETREG_RGBAQ(16, 18, 23, 0x80, 0));
    for (auto& surface : surfaces) {
      if (surface.vertices.empty()) continue;
      gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &surface.texture,
          surface.vertices.size(), surface.vertices.data());
    }
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    if (frame == 0) Trace("SSPS2 ROOM: presenting TechTest sector %ld, %u triangles, %lu textures",
                          view.sector, triangles, static_cast<unsigned long>(surfaces.size()));
    if (mode == RoomMode::Script && (frame == 120 || frame == 299 || frame == 350)) {
      Trace("SSPS2 WALK: frame %d at %.2f %.2f %.2f, yaw %.1f, %u blocked steps, %u triangles",
            frame, view.x, view.y, view.z, view.yaw, blocked, triangles);
    }
  }
  gsKit_finish();
  if (mode == RoomMode::Still) Trace("SSPS2 ROOM: rendered 180 frames");
  if (mode == RoomMode::Pad) {
    Trace("SSPS2 PAD: exit at %.2f %.2f %.2f, yaw %.1f", view.x, view.y, view.z, view.yaw);
  }
  if (mode == RoomMode::Script) {
    if (!blocked || hypotf(view.x - start.x, view.z - start.z) < 1.0f || !triangles
        || !InsideRoom(room, view.x, view.y, view.z)) {
      throw "walk must move, hit a wall and finish inside with visible geometry";
    }
    Trace("SSPS2 WALK: PASS, %u blocked steps across %d frames", blocked, frames);
  }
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
    DrawRoom(archive, GetView(), GetMode());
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
