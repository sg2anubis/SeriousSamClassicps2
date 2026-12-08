#include <Engine/StdH.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/FileSystem.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Timer.h>
#include <Engine/Base/Unzip.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/Brushes/BrushArchive.h>
#include <Engine/Graphics/Color.h>
#include <Engine/Graphics/Texture.h>
#include <Engine/Templates/DynamicArray.cpp>
#include <Engine/Templates/StaticArray.cpp>

#include "room_world.h"

#include <sifrpc.h>
#include <sio.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <gsInline.h>
#include <gsTexManager.h>
#include <libpad.h>
#include <loadfile.h>
#include <malloc.h>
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

struct RoomView {
  long sector;
  float x, y, z, yaw, pitch;
};

struct CameraVertex {
  float x, y, z, s, t;
};

struct PortalEdge {
  FLOAT3D start, end, inward;
};

struct RoomPortal {
  INDEX from, to;
  FLOAT3D center, inward;
  std::vector<PortalEdge> edges;
};

struct CameraPlane {
  FLOAT3D normal;
  float offset;
};

struct CameraTransform {
  FLOAT3D eye, right, up, forward;
  float focal;

  FLOAT3D ToCamera(const FLOAT3D& vector) const
  {
    return {vector % right, vector % up, vector % forward};
  }
};

struct RoomTexture {
  CTFileName filename;
  GSTEXTURE texture{};
  std::unique_ptr<u32, decltype(&free)> pixels{nullptr, free};
  float mexWidth = 1.0f;
  float mexHeight = 1.0f;
};

struct DrawSurface {
  RoomTexture* material;
  std::vector<RoomVertex> mesh;
  std::vector<GSPRIMSTQPOINT> vertices;
};

constexpr float Near = 0.12f;
constexpr float DegreesToRadians = 3.14159265f / 180.0f;
constexpr float HorizontalHalfTangent = 0.84f;
constexpr float WalkRadius = 0.28f;
constexpr int MaxPortalEdges = 8;
constexpr int PortalPlaneCapacity = 1 + MaxPortalEdges;
constexpr int MaxAperturePlanes = 2 * PortalPlaneCapacity;
constexpr int MaxClippedVertices = 3 + 5 + MaxAperturePlanes;
constexpr int ForegroundDepth = 128;
constexpr unsigned MaxTextureSide = 128;
constexpr int SoakFrames = 1200;
enum class RoomMode { Still, Pad, Script, Tour, Route, Soak };

struct SoakStats {
  long peakHeap = 0;
  unsigned uploads = 0;
  unsigned peakTextureBytes = 0;
  long renderMilliseconds = 0;
};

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
  if (fields == 1 && strcmp(mode, "tour") == 0) return RoomMode::Tour;
  if (fields == 1 && strcmp(mode, "route") == 0) return RoomMode::Route;
  if (fields == 1 && strcmp(mode, "soak") == 0) return RoomMode::Soak;
  throw "expected pad, script, tour, route or soak in room-mode.txt";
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
  return room.bsc_bspBSPTree.TestSphere(DOUBLE3D(x, y, z), WalkRadius) > 0;
}

bool TryStep(CBrushArchive& archive, const std::vector<RoomPortal>& portals,
             RoomView& view, float x, float z)
{
  if (!InsideRoom(*archive.ba_apbsc[view.sector], x, view.y, z)) {
    const FLOAT3D candidate(x, view.y, z);
    const auto link = std::find_if(portals.begin(), portals.end(), [&](const RoomPortal& portal) {
      if (portal.from != view.sector
          || fabsf((candidate - portal.center) % portal.inward) > WalkRadius) return false;
      if (archive.ba_apbsc[portal.to]->bsc_bspBSPTree.TestSphere(
            FLOATtoDOUBLE(candidate), WalkRadius) < 0) return false;
      return std::all_of(portal.edges.begin(), portal.edges.end(), [&](const PortalEdge& edge) {
        return ((candidate - edge.start) % edge.inward) >= WalkRadius;
      });
    });
    if (link == portals.end()) return false;
    if (((candidate - link->center) % link->inward) < 0) view.sector = link->to;
  }
  view.x = x;
  view.z = z;
  return true;
}

bool MoveView(CBrushArchive& archive, const std::vector<RoomPortal>& portals,
              RoomView& view, const RoomInput& input)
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
  if (TryStep(archive, portals, view, view.x + dx, view.z + dz)) return true;
  // Try each axis so diagonal input can slide along the room boundary.
  if (dx != 0) TryStep(archive, portals, view, view.x + dx, view.z);
  if (dz != 0) TryStep(archive, portals, view, view.x, view.z + dz);
  return false;
}

CTString GetLevel()
{
  const CTString path = _fnmApplicationPath + "room-world.txt";
  FILE* file = fopen(path, "r");
  if (!file) return "TechTest.wld";
  char filename[128];
  const int fields = fscanf(file, "%127s", filename);
  fclose(file);
  if (fields != 1 || strpbrk(filename, "/\\:") || strlen(filename) < 5
      || strcmp(filename + strlen(filename) - 4, ".wld") != 0) {
    throw "room-world.txt requires a world filename in Levels";
  }
  return filename;
}

std::vector<ULONG> GetModelIds()
{
  const CTString path = _fnmApplicationPath + "room-models.txt";
  std::vector<ULONG> ids;
  FILE* file = fopen(path, "r");
  if (!file) return ids;
  ULONG id;
  int fields;
  while ((fields = fscanf(file, "%lu", &id)) == 1) {
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
  }
  fclose(file);
  if (fields != EOF) throw "room-models.txt requires whitespace-separated entity IDs";
  return ids;
}

RoomView GetView(RoomMode mode, const CTString& level)
{
  RoomView view{3, -185.0f, 6.0f, 25.0f, 83.0f, -5.0f};
  if (level == "01_Hatshepsut.wld") view = {53, 0, 33.7f, -327.25f, 0, -4};
  if (mode == RoomMode::Tour || mode == RoomMode::Route || mode == RoomMode::Soak) {
    view = {3, -176.0f, 3.0f, 17.0f, 0.0f, -4.0f};
  } else if (level != "TechTest.wld" && level != "01_Hatshepsut.wld") {
    throw "this world requires room-view.txt";
  }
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

void DecodeTexture(RoomTexture& material)
{
  CTFileStream source;
  source.Open_t(material.filename);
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

  auto& texture = material.texture;
  material.mexWidth = info.width;
  material.mexHeight = info.height;
  texture.Width = Min(width, MaxTextureSide);
  texture.Height = Min(height, MaxTextureSide);
  texture.PSM = GS_PSM_CT32;
  texture.Filter = GS_FILTER_LINEAR;
  const auto bytes = gsKit_texture_size(texture.Width, texture.Height, texture.PSM);
  material.pixels.reset(static_cast<u32*>(memalign(128, bytes)));
  if (!material.pixels) throw "could not allocate decoded room texture";
  texture.Mem = material.pixels.get();
  const unsigned stepX = width / texture.Width;
  const unsigned stepY = height / texture.Height;
  for (unsigned y = 0; y < texture.Height; ++y) {
    for (unsigned x = 0; x < texture.Width; ++x) {
      material.pixels.get()[y * texture.Width + x] =
          (rgba[y * stepY * width + x * stepX] & 0x00ffffffu) | 0x80000000u;
    }
  }
  Trace("SSPS2 ROOM: texture %s %ux%u", static_cast<const char*>(material.filename),
        static_cast<unsigned>(texture.Width), static_cast<unsigned>(texture.Height));
}

RoomTexture* FindOrDecodeTexture(const CTFileName& name,
                                 std::vector<std::unique_ptr<RoomTexture>>& materials)
{
  const auto existing = std::find_if(materials.begin(), materials.end(),
                                     [&](const std::unique_ptr<RoomTexture>& m) { return m->filename == name; });
  if (existing != materials.end()) return existing->get();
  auto material = std::make_unique<RoomTexture>();
  material->filename = name;
  DecodeTexture(*material);
  materials.push_back(std::move(material));
  return materials.back().get();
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

int ClipTriangle(CameraVertex* vertices, float verticalHalfTangent,
                 const CameraPlane* aperture, int apertureCount)
{
  int count = 3;
  for (int plane = 0; plane < 5 + apertureCount && count; ++plane) {
    const auto distanceToPlane = [&](const CameraVertex& v) {
      if (plane < 5) return ClipDistance(v, plane, verticalHalfTangent);
      const auto& clip = aperture[plane - 5];
      return (FLOAT3D(v.x, v.y, v.z) % clip.normal) - clip.offset;
    };
    CameraVertex output[MaxClippedVertices];
    int used = 0;
    CameraVertex last = vertices[count - 1];
    float previous = distanceToPlane(last);
    for (int i = 0; i < count; ++i) {
      const CameraVertex current = vertices[i];
      const float distance = distanceToPlane(current);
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

void AddPortals(CBrushSector& source, const RoomBrushTransform& transform,
                const std::vector<INDEX>& allowed,
                std::vector<RoomPortal>& portals)
{
  FOREACHINSTATICARRAY(source.bsc_abpoPolygons, CBrushPolygon, polygon) {
    if (!(polygon->bpo_ulFlags & BPOF_PORTAL) || !(polygon->bpo_ulFlags & BPOF_PASSABLE)) continue;
    const INDEX edges = polygon->bpo_abpePolygonEdges.Count();
    if (edges < 3 || edges > MaxPortalEdges) continue;
    RoomPortal portal{};
    portal.from = source.bsc_iInWorld;
    portal.center = FLOAT3D(0, 0, 0);
    const FLOAT3D normal = DOUBLEtoFLOAT(polygon->bpo_pbplPlane->GetPreciseRelative());
    portal.inward = normal * transform.rotation;
    FOREACHINSTATICARRAY(polygon->bpo_abpePolygonEdges, CBrushPolygonEdge, edge) {
      CBrushVertex *a, *b;
      edge->GetVertices(a, b);
      const auto start = DOUBLEtoFLOAT(a->GetPreciseRelative()) * transform.rotation + transform.position;
      const auto end = DOUBLEtoFLOAT(b->GetPreciseRelative()) * transform.rotation + transform.position;
      portal.edges.push_back({start, end, FLOAT3D(0, 0, 0)});
      portal.center += start;
    }
    portal.center /= static_cast<float>(edges);
    if (source.bsc_bspBSPTree.TestSphere(FLOATtoDOUBLE(portal.center + portal.inward * 0.1f), 0.01) <= 0) {
      portal.inward = -portal.inward;
    }
    bool convex = true;
    for (auto& edge : portal.edges) {
      edge.inward = (portal.inward * (edge.end - edge.start)).SafeNormalize();
      if (((portal.center - edge.start) % edge.inward) < 0) edge.inward = -edge.inward;
      for (const auto& other : portal.edges) {
        if (((other.start - edge.start) % edge.inward) < -0.005f) convex = false;
      }
    }
    if (!convex) continue;
    FOREACHDSTOFSRC(polygon->bpo_rsOtherSideSectors, CBrushSector, bsc_rdOtherSidePortals, next)
      if (next == &source || next->bsc_pbmBrushMip != source.bsc_pbmBrushMip
          || (next->bsc_ulFlags & BSCF_HIDDEN) || !(next->bsc_ulTempFlags & BSCTF_PRELOADEDBSP)
          || (!allowed.empty() && std::find(allowed.begin(), allowed.end(), next->bsc_iInWorld) == allowed.end())) {
        continue;
      }
      if (next->bsc_bspBSPTree.TestSphere(FLOATtoDOUBLE(portal.center - portal.inward * 0.1f), 0.01) <= 0) {
        continue;
      }
      portal.to = next->bsc_iInWorld;
      portals.push_back(portal);
    ENDFOR
  }
}

int PortalAperture(const RoomPortal& portal, const CameraTransform& camera, CameraPlane* planes)
{
  const auto center = portal.center - camera.eye;
  planes[0] = {camera.ToCamera(-portal.inward), center % -portal.inward};
  int count = 1;
  // At the seam the opening fills the view and its edge planes collapse to the portal plane.
  if (fabsf(planes[0].offset) < 0.005f) return count;
  for (const auto& edge : portal.edges) {
    auto normal = (edge.start - camera.eye) * (edge.end - camera.eye);
    if ((center % normal) < 0) normal = -normal;
    planes[count++] = {camera.ToCamera(normal), 0};
  }
  return count;
}

std::vector<DrawSurface> LoadSurfaces(CBrushSector& room, const RoomBrushTransform& transform,
                                      std::vector<std::unique_ptr<RoomTexture>>& materials)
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
    RoomTexture* const material = FindOrDecodeTexture(*name, materials);
    auto surface = std::find_if(surfaces.begin(), surfaces.end(),
                                [&](const DrawSurface& s) { return s.material == material; });
    if (surface == surfaces.end()) {
      surfaces.push_back({material, {}, {}});
      surface = surfaces.end() - 1;
    }
    for (INDEX element = 0; element + 2 < polygon->bpo_aiTriangleElements.Count(); element += 3) {
      for (int i = 0; i < 3; ++i) {
        const INDEX index = polygon->bpo_aiTriangleElements[element + i];
        const FLOAT3D point = DOUBLEtoFLOAT(polygon->bpo_apbvxTriangleVertices[index]->GetPreciseRelative());
        MEX2D uv;
        layer.GetMapping().GetTextureCoordinates(basis, point, uv);
        surface->mesh.push_back({point * transform.rotation + transform.position,
                                 static_cast<float>(uv(1)), static_cast<float>(uv(2))});
      }
    }
  }
  return surfaces;
}

unsigned ProjectRoom(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces,
                     const CameraPlane* aperture = nullptr, int apertureCount = 0,
                     bool background = false)
{
  const float verticalHalfTangent = (gs->Height * 0.5f) / camera.focal;
  const int depthBase = background ? 1 : ForegroundDepth;
  const int depthRange = background ? ForegroundDepth - 2 : 65535 - ForegroundDepth;
  unsigned triangles = 0;
  for (auto& surface : surfaces) {
    const RoomTexture& material = *surface.material;
    for (size_t element = 0; element < surface.mesh.size(); element += 3) {
      CameraVertex vertices[MaxClippedVertices];
      for (int i = 0; i < 3; ++i) {
        const auto& vertex = surface.mesh[element + i];
        const FLOAT3D v = camera.ToCamera(vertex.point - camera.eye);
        vertices[i] = {v(1), v(2), v(3), vertex.s, vertex.t};
      }
      const int count = ClipTriangle(vertices, verticalHalfTangent, aperture, apertureCount);
      if (count < 3) continue;
      GSPRIMSTQPOINT projected[MaxClippedVertices];
      for (int i = 0; i < count; ++i) {
        const auto& v = vertices[i];
        const float q = 1.0f / v.z;
        const float x = gs->Width * 0.5f + camera.focal * v.x * q;
        const float y = gs->Height * 0.5f - camera.focal * v.y * q;
        const int depth = depthBase + static_cast<int>(Clamp(Near * q, 0.0f, 1.0f) * depthRange);
        projected[i].xyz2 = vertex_to_XYZ2(gs, x, y, depth);
        projected[i].rgbaq = color_to_RGBAQ(0x80, 0x80, 0x80, 0x80, q);
        projected[i].stq = vertex_to_STQ(v.s * q / material.mexWidth, v.t * q / material.mexHeight);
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

struct RoomMesh {
  INDEX sector;
  std::vector<DrawSurface> surfaces;
};

struct RoomScene {
  std::vector<RoomPortal> portals;
  std::vector<std::unique_ptr<RoomTexture>> materials;
  std::vector<RoomMesh> meshes;
  std::vector<RoomMesh> background;
  std::vector<RoomMesh> models;
};

unsigned TextureBytes(const RoomScene& scene)
{
  unsigned bytes = 0;
  for (const auto& m : scene.materials) {
    bytes += gsKit_texture_size(m->texture.Width, m->texture.Height, m->texture.PSM);
  }
  return bytes;
}

void SampleSoak(SoakStats& stats, const RoomScene& scene)
{
  stats.peakHeap = Max(stats.peakHeap, static_cast<long>(mallinfo().uordblks));
  stats.peakTextureBytes = Max(stats.peakTextureBytes, TextureBytes(scene));
}

bool UsesTexture(const std::vector<RoomMesh>& meshes, const RoomTexture* material)
{
  for (const auto& mesh : meshes) {
    for (const auto& surface : mesh.surfaces) {
      if (surface.material == material) return true;
    }
  }
  return false;
}

void LoadRegion(GSGLOBAL* gs, CBrushArchive& archive, const RoomBrushTransform& transform,
                INDEX center, bool usePortals, RoomScene& scene)
{
  scene.portals.clear();
  std::vector<INDEX> sectors{center};
  if (usePortals) {
    size_t direct = 1;
    for (size_t i = 0; i < direct; ++i) {
      const size_t first = scene.portals.size();
      AddPortals(*archive.ba_apbsc[sectors[i]], transform, {}, scene.portals);
      for (size_t p = first; p < scene.portals.size(); ++p) {
        const INDEX sector = scene.portals[p].to;
        if (std::find(sectors.begin(), sectors.end(), sector) == sectors.end()) sectors.push_back(sector);
      }
      if (i == 0) direct = sectors.size();
    }
    for (size_t i = direct; i < sectors.size(); ++i) {
      AddPortals(*archive.ba_apbsc[sectors[i]], transform, sectors, scene.portals);
    }
  }
  scene.meshes.erase(std::remove_if(scene.meshes.begin(), scene.meshes.end(), [&](const RoomMesh& mesh) {
    return std::find(sectors.begin(), sectors.end(), mesh.sector) == sectors.end();
  }), scene.meshes.end());
  scene.materials.erase(
      std::remove_if(scene.materials.begin(), scene.materials.end(), [&](const std::unique_ptr<RoomTexture>& m) {
        if (UsesTexture(scene.meshes, m.get()) || UsesTexture(scene.background, m.get())
            || UsesTexture(scene.models, m.get())) return false;
        gsKit_TexManager_free(gs, &m->texture);
        return true;
      }), scene.materials.end());
  for (const INDEX sector : sectors) {
    const auto mesh = std::find_if(scene.meshes.begin(), scene.meshes.end(),
                                   [&](const RoomMesh& item) { return item.sector == sector; });
    if (mesh == scene.meshes.end()) {
      scene.meshes.push_back({sector, LoadSurfaces(*archive.ba_apbsc[sector], transform, scene.materials)});
    }
  }
  if (usePortals) {
    Trace("SSPS2 REGION: sector %ld, %lu sectors, %lu textures, %u texture bytes",
          static_cast<long>(center), static_cast<unsigned long>(scene.meshes.size()),
          static_cast<unsigned long>(scene.materials.size()), TextureBytes(scene));
  }
}

unsigned ProjectScene(GSGLOBAL* gs, const RoomView& view, RoomScene& scene,
                      const RoomBrushTransform& backgroundViewer,
                      unsigned& throughPortal, unsigned& backgroundTriangles, unsigned& modelTriangles)
{
  const float yaw = view.yaw * DegreesToRadians;
  const float pitch = view.pitch * DegreesToRadians;
  const CameraTransform camera{
      {view.x, view.y, view.z},
      {cosf(yaw), 0, sinf(yaw)},
      {-sinf(yaw) * sinf(pitch), cosf(pitch), cosf(yaw) * sinf(pitch)},
      {sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch)},
      (gs->Width * 0.5f) / HorizontalHalfTangent};
  throughPortal = 0;
  backgroundTriangles = 0;
  modelTriangles = 0;
  for (auto& mesh : scene.models) {
    for (auto& surface : mesh.surfaces) surface.vertices.clear();
    modelTriangles += ProjectRoom(gs, camera, mesh.surfaces);
  }
  if (!scene.background.empty()) {
    const CameraTransform backgroundCamera{
        backgroundViewer.position,
        camera.right * backgroundViewer.rotation,
        camera.up * backgroundViewer.rotation,
        camera.forward * backgroundViewer.rotation,
        camera.focal};
    for (auto& mesh : scene.background) {
      for (auto& surface : mesh.surfaces) surface.vertices.clear();
      backgroundTriangles += ProjectRoom(gs, backgroundCamera, mesh.surfaces, nullptr, 0, true);
    }
  }
  for (auto& mesh : scene.meshes) {
    for (auto& surface : mesh.surfaces) surface.vertices.clear();
  }
  const auto project = [&](INDEX sector, const CameraPlane* planes, int count) {
    auto mesh = std::find_if(scene.meshes.begin(), scene.meshes.end(),
                             [&](const RoomMesh& room) { return room.sector == sector; });
    return ProjectRoom(gs, camera, mesh->surfaces, planes, count);
  };
  const unsigned origin = project(view.sector, nullptr, 0);
  for (const auto& door : scene.portals) {
    if (door.from != view.sector) continue;
    CameraPlane aperture[MaxAperturePlanes];
    const int count = PortalAperture(door, camera, aperture);
    throughPortal += project(door.to, aperture, count);
    for (const auto& next : scene.portals) {
      if (next.from != door.to || next.to == view.sector) continue;
      const int nextCount = PortalAperture(next, camera, aperture + count);
      throughPortal += project(next.to, aperture, count + nextCount);
    }
  }
  return origin + throughPortal + modelTriangles;
}

unsigned DrawMeshes(GSGLOBAL* gs, std::vector<RoomMesh>& meshes)
{
  unsigned uploads = 0;
  for (auto& mesh : meshes) {
    for (auto& surface : mesh.surfaces) {
      if (surface.vertices.empty()) continue;
      auto& texture = surface.material->texture;
      uploads += gsKit_TexManager_bind(gs, &texture) != 0;
      if (!texture.Vram) throw "room texture could not be uploaded to the GS";
      gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &texture,
          surface.vertices.size(), surface.vertices.data());
    }
  }
  return uploads;
}

void DrawRoom(RoomWorld& world, RoomView view, RoomMode mode, SoakStats* stats)
{
  CBrushArchive& archive = world.brushes;
  if (view.sector < 0 || view.sector >= archive.ba_apbsc.Count()) throw "invalid world sector";
  CBrushSector& room = *archive.ba_apbsc[view.sector];
  const RoomBrushTransform& transform = world.Transform_t(room);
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
  gsKit_TexManager_init(gs);
  gsKit_TexManager_setmode(gs, ETM_INLINE);
  RoomScene scene;
  for (const auto& placement : world.models) {
    auto mesh = ReadRoomModelMesh_t(placement);
    auto* material = FindOrDecodeTexture(placement.texture, scene.materials);
    Trace("SSPS2 MODEL: entity %lu, %s, %lu opaque triangles",
          placement.id, static_cast<const char*>(placement.filename),
          static_cast<unsigned long>(mesh.size() / 3));
    RoomMesh object{-1, {}};
    object.surfaces.push_back({material, std::move(mesh), {}});
    scene.models.push_back(std::move(object));
  }
  for (const INDEX sector : world.BackgroundSectors()) {
    CBrushSector& background = *archive.ba_apbsc[sector];
    scene.background.push_back({sector, LoadSurfaces(background, world.Transform_t(background), scene.materials)});
  }
  const bool longRoute = mode == RoomMode::Route || mode == RoomMode::Soak;
  const bool usePortals = mode == RoomMode::Pad || mode == RoomMode::Tour || longRoute;
  LoadRegion(gs, archive, transform, view.sector, usePortals, scene);
  if (stats) SampleSoak(*stats, scene);
  unsigned throughPortal = 0;
  unsigned backgroundTriangles = 0;
  unsigned modelTriangles = 0;
  unsigned triangles = ProjectScene(gs, view, scene, world.backgroundViewer, throughPortal, backgroundTriangles, modelTriangles);
  if (!triangles) throw "the room camera has no visible textured triangles";
  const RoomView start = view;
  unsigned blocked = 0;
  const unsigned initialPortalTriangles = throughPortal;
  int frames = 180;
  if (mode == RoomMode::Script) frames = 420;
  if (mode == RoomMode::Tour) frames = 330;
  if (mode == RoomMode::Route) frames = 650;
  if (mode == RoomMode::Soak) frames = SoakFrames;
  const CTimerValue started = _pTimer->GetHighPrecisionTimer();
  for (int frame = 0; mode == RoomMode::Pad || frame < frames; ++frame) {
    RoomInput input;
    if (mode == RoomMode::Pad) input = pad.Read();
    if (mode == RoomMode::Script && frame >= 45 && frame < 300) input.forward = -1;
    if (mode == RoomMode::Script && frame >= 300 && frame < 350) {
      input.forward = 0.8f;
      input.turn = 1;
    }
    if ((mode == RoomMode::Tour || longRoute) && frame >= 45 && frame < 220) input.forward = 1;
    if (mode == RoomMode::Tour && frame >= 240 && frame < 255) input.turn = 1;
    if (longRoute && frame >= 240 && frame < 296) input.turn = 1;
    if (longRoute && frame >= 315 && frame < 570) input.forward = 1;
    if (input.exit) break;
    if (input.forward || input.strafe || input.turn || input.look) {
      const long before = view.sector;
      if (!MoveView(archive, scene.portals, view, input)) ++blocked;
      if (view.sector != before) {
        Trace("SSPS2 PORTAL: crossed %ld -> %ld at %.2f %.2f %.2f",
              before, view.sector, view.x, view.y, view.z);
        dmaKit_wait_fast();
        LoadRegion(gs, archive, transform, view.sector, usePortals, scene);
        if (stats) SampleSoak(*stats, scene);
      }
      triangles = ProjectScene(gs, view, scene, world.backgroundViewer, throughPortal, backgroundTriangles, modelTriangles);
    }
    UBYTE red, green, blue;
    ColorToRGB(world.backgroundColor, red, green, blue);
    gsKit_clear(gs, GS_SETREG_RGBAQ(red, green, blue, 0x80, 0));
    const unsigned backgroundUploads = DrawMeshes(gs, scene.background);
    const unsigned foregroundUploads = DrawMeshes(gs, scene.meshes);
    const unsigned modelUploads = DrawMeshes(gs, scene.models);
    if (stats) {
      stats->uploads += backgroundUploads + foregroundUploads + modelUploads;
      if (frame % 60 == 0) SampleSoak(*stats, scene);
    }
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);
    if (frame == 0) Trace("SSPS2 ROOM: presenting %s sector %ld, %u triangles, %lu textures",
                          static_cast<const char*>(world.name), view.sector, triangles,
                          static_cast<unsigned long>(scene.meshes.front().surfaces.size()));
    if (frame == 0 && !scene.background.empty()) {
      Trace("SSPS2 SKY: anchored background renders %u triangles", backgroundTriangles);
    }
    if (frame == 0 && !scene.models.empty()) {
      Trace("SSPS2 MODEL: presenting %u triangles from placed models", modelTriangles);
    }
    if (mode == RoomMode::Tour && (frame == 0 || frame == 120 || frame == 285)) {
      Trace("SSPS2 PORTAL: frame %d sector %ld, %u triangles (%u through portals)",
            frame, view.sector, triangles, throughPortal);
    }
    if (longRoute && frame == 600) {
      Trace("SSPS2 ROUTE: frame %d sector %ld, %u triangles (%u through portals)",
            frame, view.sector, triangles, throughPortal);
    }
    if (mode == RoomMode::Script && (frame == 120 || frame == 299 || frame == 350)) {
      Trace("SSPS2 WALK: frame %d at %.2f %.2f %.2f, yaw %.1f, %u blocked steps, %u triangles",
            frame, view.x, view.y, view.z, view.yaw, blocked, triangles);
    }
  }
  gsKit_finish();
  if (stats) {
    CTimerValue elapsed = _pTimer->GetHighPrecisionTimer() - started;
    stats->renderMilliseconds = static_cast<long>(elapsed.GetMilliseconds());
  }
  for (const auto& material : scene.materials) gsKit_TexManager_free(gs, &material->texture);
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
  if (mode == RoomMode::Tour) {
    if (!initialPortalTriangles || view.sector != 18 || start.sector != 3 || !triangles
        || !InsideRoom(*archive.ba_apbsc[view.sector], view.x, view.y, view.z)) {
      throw "tour must see the next sector and finish inside sector 18";
    }
    Trace("SSPS2 PORTAL: PASS, %d frames", frames);
  }
  if (longRoute) {
    if (view.sector != 6 || start.sector != 3 || !triangles
        || !InsideRoom(*archive.ba_apbsc[view.sector], view.x, view.y, view.z)) {
      throw "route must leave the starting neighborhood and finish inside sector 6";
    }
    Trace("SSPS2 ROUTE: PASS, %d frames", frames);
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
    UNZIPAddArchive(_fnmApplicationPath + "1_00c.gro");
    UNZIPReadDirectoriesReverse_t();
    const CTString level = GetLevel();
    const RoomMode mode = GetMode();
    const auto modelIds = GetModelIds();
    if (level != "TechTest.wld" && mode != RoomMode::Still && mode != RoomMode::Pad) {
      throw "scripted walks require TechTest.wld";
    }
    const int cycles = mode == RoomMode::Soak ? 3 : 1;
    long previousRetained = 0;
    long totalRenderMilliseconds = 0;
    for (int cycle = 1; cycle <= cycles; ++cycle) {
      SoakStats stats;
      {
        RoomWorld world;
        world.Read_t(CTFILENAME("Levels\\") + CTFileName(level), modelIds);
        Trace("SSPS2 ROOM: %s", static_cast<const char*>(world.name));
        Trace("SSPS2 ROOM: archive loaded, %ld brushes and %lu texture references",
              static_cast<long>(world.brushes.ba_abrBrushes.Count()),
              static_cast<unsigned long>(textureReferences.size()));
        DrawRoom(world, GetView(mode, level), mode, mode == RoomMode::Soak ? &stats : nullptr);
      }
      textureReferences.clear();
      if (mode == RoomMode::Soak) {
        totalRenderMilliseconds += stats.renderMilliseconds;
        const long retained = mallinfo().uordblks;
        Trace("SSPS2 SOAK: cycle %d, %ld ms, EE peak sample %ld B, retained %ld B, texture peak %u B, %u uploads",
              cycle, stats.renderMilliseconds, stats.peakHeap, retained, stats.peakTextureBytes, stats.uploads);
        if (cycle == cycles && retained > previousRetained) throw "EE heap grew after the warm reload";
        previousRetained = retained;
      }
    }
    if (mode == RoomMode::Soak) {
      if (totalRenderMilliseconds < 60000) throw "soak did not reach 60 seconds of rendering";
      Trace("SSPS2 SOAK: PASS, %d load/unload cycles, %d frames, %ld rendering ms",
            cycles, cycles * SoakFrames, totalRenderMilliseconds);
    }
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
