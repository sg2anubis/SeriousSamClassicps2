#include <Engine/StdH.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Brushes/Brush.h>
#include <Engine/Graphics/Texture.h>
#include <Engine/Templates/BSP.h>
#include <Engine/Templates/BSP_internal.h>
#include <Engine/Templates/StaticArray.cpp>

#include "room_render.h"

#include <dmaKit.h>
#include <gsInline.h>
#include <gsTexManager.h>
#include <malloc.h>
#include <sio.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include "indexed_courtyard.h"
#if defined(SSPS2_RAMP_XGKICK) || defined(SSPS2_RAMP_LIBRW)
#include "courtyard_xgkick.h"
#elif defined(SSPS2_RAMP_READBACK)
#include "courtyard_vu1.h"
#endif

#if defined(SSPS2_RAMP_LIBRW)
#include "courtyard_librw.h"
#endif

#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
#include "experiments/librw/courtyard-capture.h"
#endif

namespace {

struct CameraVertex {
  float x, y, z, s, t;
};

constexpr float DegreesToRadians = 3.14159265f / 180.0f;
constexpr float HorizontalHalfTangent = 0.84f;
constexpr int MaxClippedVertices = 3 + 5 + MaxAperturePlanes;
constexpr int ForegroundDepth = 128;
constexpr int ViewModelDepth = 64512;
constexpr unsigned MaxTextureSide = 128;

void DecodeTexture(RoomTexture& material, bool preserveAlpha)
{
  CTFileStream source;
  source.Open_t(material.filename);
  source.ExpectID_t("TVER");
  INDEX version;
  source >> version;
  if (version != 3 && version != 4) throw "room texture requires version 3 or 4";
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
  const bool alpha = (info.flags & TEX_ALPHACHANNEL) != 0;
  if (version == 3 && info.frameSize < static_cast<SLONG>(width * height * sizeof(UWORD))) {
    throw "truncated version 3 room texture frame";
  }

  auto& texture = material.texture;
  material.mexWidth = info.width;
  material.mexHeight = info.height;
  texture.Width = Min(width, MaxTextureSide);
  texture.Height = Min(height, MaxTextureSide);
  const bool indexed = texture.PSM == GS_PSM_T8;
  texture.Filter = GS_FILTER_LINEAR;
  const auto bytes = gsKit_texture_size(texture.Width, texture.Height, indexed ? GS_PSM_CT16 : texture.PSM);
  material.pixels.reset(static_cast<u32*>(memalign(128, bytes)));
  if (!material.pixels) throw "could not allocate decoded room texture";
  texture.Mem = material.pixels.get();
  const unsigned stepX = width / texture.Width;
  const unsigned stepY = height / texture.Height;
  const unsigned sourcePixelBytes = version == 3 ? 2 : (alpha ? 4 : 3);
  ULONG rgba[1024];
  UWORD packed[1024];
  for (unsigned y = 0; y < texture.Height; ++y) {
    if (version == 4) {
      ReadTextureV4Pixels_t(source, rgba, width, alpha);
    } else {
      source.Read_t(packed, width * sizeof(UWORD));
    }
    for (unsigned x = 0; x < texture.Width; ++x) {
      const unsigned index = x * stepX;
      const ULONG pixel = version == 4 ? rgba[index] : DecodeTextureV3Pixel(packed[index], alpha);
      const unsigned destination = y * texture.Width + x;
      if (preserveAlpha) {
        const ULONG opacity = alpha ? ((pixel >> 24) + 1u) / 2u : 0x80u;
        material.pixels.get()[destination] = (pixel & 0x00ffffffu) | (opacity << 24);
      } else {
        auto* const texels = reinterpret_cast<u16*>(material.pixels.get());
        texels[destination] = ((pixel >> 3) & 0x001f) | ((pixel >> 6) & 0x03e0)
                            | ((pixel >> 9) & 0x7c00) | 0x8000;
      }
    }
    if (stepY > 1 && y + 1 < texture.Height) {
      source.Seek_t((stepY - 1) * width * sourcePixelBytes, CTStream::SD_CUR);
    }
  }
  if (indexed) {
    texture.ClutPSM = GS_PSM_CT32;
    const unsigned texBytes = gsKit_texture_size(texture.Width, texture.Height, texture.PSM);
    const unsigned clutBytes = gsKit_texture_size(16, 16, texture.ClutPSM);
    std::unique_ptr<u32, decltype(&free)> indexedPixels(
        static_cast<u32*>(memalign(128, texBytes + clutBytes)), free);
    if (!indexedPixels) throw "could not allocate indexed courtyard texture";
    std::memset(indexedPixels.get(), 0, texBytes + clutBytes);
    auto* const indices = reinterpret_cast<u8*>(indexedPixels.get());
    auto* const palette = reinterpret_cast<u32*>(indices + texBytes);
    courtyard::Quantize(reinterpret_cast<const u16*>(material.pixels.get()),
                        texture.Width * texture.Height, indices, palette);
    material.pixels = std::move(indexedPixels);
    texture.Mem = material.pixels.get();
    texture.Clut = palette;
    TraceRoom("COURTYARD CLUT: %s vram=%u direct=%u", static_cast<const char*>(material.filename),
              texBytes + clutBytes, gsKit_texture_size(texture.Width, texture.Height, GS_PSM_CT16));
  }
  TraceRoom("SSPS2 ROOM: texture %s %ux%u", static_cast<const char*>(material.filename),
        static_cast<unsigned>(texture.Width), static_cast<unsigned>(texture.Height));
}

float ClipDistance(const CameraVertex& v, int plane, float nearClip,
                   float horizontalHalfTangent, float verticalHalfTangent)
{
  switch (plane) {
    case 0: return v.z - nearClip;
    case 1: return v.z * horizontalHalfTangent + v.x;
    case 2: return v.z * horizontalHalfTangent - v.x;
    case 3: return v.z * verticalHalfTangent + v.y;
    default: return v.z * verticalHalfTangent - v.y;
  }
}

CameraVertex Interpolate(const CameraVertex& a, const CameraVertex& b, float t)
{
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
          a.s + (b.s - a.s) * t, a.t + (b.t - a.t) * t};
}

int ClipTriangle(CameraVertex* vertices, float nearClip, float horizontalHalfTangent, float verticalHalfTangent,
                 const CameraPlane* aperture, int apertureCount)
{
  int count = 3;
  for (int plane = 0; plane < 5 + apertureCount; ++plane) {
    const auto distanceToPlane = [&](const CameraVertex& v) {
      if (plane < 5) return ClipDistance(v, plane, nearClip, horizontalHalfTangent, verticalHalfTangent);
      const auto& clip = aperture[plane - 5];
      return (FLOAT3D(v.x, v.y, v.z) % clip.normal) - clip.offset;
    };
    float distances[MaxClippedVertices];
    int inside = 0;
    for (int i = 0; i < count; ++i) {
      distances[i] = distanceToPlane(vertices[i]);
      inside += distances[i] >= 0;
    }
    if (inside == count) continue;
    if (inside == 0) return 0;

    CameraVertex output[MaxClippedVertices];
    int used = 0;
    CameraVertex last = vertices[count - 1];
    float previous = distances[count - 1];
    for (int i = 0; i < count; ++i) {
      const CameraVertex current = vertices[i];
      const float distance = distances[i];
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
          || (next->bsc_ulFlags & BSCF_HIDDEN) || !next->bsc_bspBSPTree.bt_pbnRoot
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

bool PortalMightBeVisible(const RoomPortal& portal, const CameraTransform& camera,
                          float horizontal, float vertical,
                          const CameraPlane* parent, int parentCount)
{
  // Near a seam the eye can be inside the opening before the active sector changes.
  if (fabsf((portal.center - camera.eye) % portal.inward) < 0.12f) return true;
  FLOAT3D corners[MaxPortalEdges];
  unsigned outside = (1u << 5) - 1u;
  for (std::size_t i = 0; i < portal.edges.size(); ++i) {
    const auto corner = camera.ToCamera(portal.edges[i].start - camera.eye);
    corners[i] = corner;
    unsigned mask = 0;
    const CameraVertex vertex{corner(1), corner(2), corner(3), 0, 0};
    for (int plane = 0; plane < 5; ++plane) {
      if (ClipDistance(vertex, plane, 0, horizontal, vertical) < 0) mask |= 1u << plane;
    }
    outside &= mask;
  }
  if (outside != 0) return false;

  for (int plane = 0; plane < parentCount; ++plane) {
    const auto& clip = parent[plane];
    if (std::all_of(corners, corners + portal.edges.size(), [&](const FLOAT3D& corner) {
      return (corner % clip.normal) - clip.offset < -0.0001f;
    })) return false;
  }
  return true;
}

// Returns the whole number of texture repeats to subtract from one polygon so
// its coordinates start in [0, 1). REPEAT wrap makes the shift invisible. The
// GS keeps only part of the S and T mantissa, so large repeat counts lose the
// fractional precision it samples with. PCSX2 computes these in full floats.
struct UvMode {
  unsigned texelCap;  // largest |coordinate| in texels; 0 leaves triangles whole
  bool recenter;
  bool centered;      // shift toward the middle so coordinates can go negative
  const char* label;
};

// Hardware A/B sweep, cycled with the D-pad. Mode 0 is the default. Sony
// documents a GS texel range of about +/-2047 for STQ coordinates, so 1920
// stays inside it. Smaller caps split far more triangles: 512 raises the
// courtyard from about 750 to 10,000 triangles on the EE path.
constexpr UvMode UvModes[] = {
  // +-1920 is the default: clean on a real PS2 and the fewest extra triangles.
  {1920, true, true, "UV +-1920"},
  {1920, true, false, "UV 1920"},
  {1024, true, false, "UV 1024"},
  {512, true, false, "UV 512"},
  {0, true, false, "UV WHOLE+SHIFT"},
  {0, false, false, "UV ORIGINAL"},
};
constexpr int UvModeCount = sizeof(UvModes) / sizeof(UvModes[0]);
int uvMode = 0;
#if defined(SSPS2_RAMP_LIBRW)
constexpr UvMode librwRampMode{1024, true, false, "LIBRW UV 1024"};
#endif

template <typename Vertex>
void RecenterRepeats(Vertex* vertices, int count, float width, float height, const UvMode& mode)
{
  if (!mode.recenter) return;
  float minS = vertices[0].s, minT = vertices[0].t, maxS = minS, maxT = minT;
  for (int i = 1; i < count; ++i) {
    minS = std::min(minS, vertices[i].s);
    minT = std::min(minT, vertices[i].t);
    maxS = std::max(maxS, vertices[i].s);
    maxT = std::max(maxT, vertices[i].t);
  }
  const float shiftS = mode.centered ? floorf((minS + maxS) * 0.5f / width + 0.5f) * width
                                     : floorf(minS / width) * width;
  const float shiftT = mode.centered ? floorf((minT + maxT) * 0.5f / height + 0.5f) * height
                                     : floorf(minT / height) * height;
  for (int i = 0; i < count; ++i) {
    vertices[i].s -= shiftS;
    vertices[i].t -= shiftT;
  }
}

bool roomUsedVu1Projection = false;

bool IsCourtyardRampFloor(const DrawSurface& surface)
{
  return !surface.alphaTest &&
      stricmp(surface.material->filename, "Textures/Levels/Hatshepsut/Floor1.tex") == 0;
}

// Largest edge span, in repeats, that keeps a recentered piece under the
// mode's texel cap. Recentering leaves up to one repeat of offset.
// Edge spans bound the triangle's extent, since a triangle's range in s or t
// is the largest difference between two of its corners.
float MaxRepeatsFor(const GSTEXTURE& texture, const UvMode& mode)
{
  if (!mode.texelCap) return 0.0f;
  const unsigned side = std::max(texture.Width, texture.Height);
  // A centered piece reaches half its span plus half a repeat on each side.
  const float reach = static_cast<float>(mode.texelCap) / side;
  return std::max(1.0f, mode.centered ? 2.0f * reach - 1.0f : reach - 1.0f);
}

constexpr int MaxSubdivisionDepth = 10;

RoomVertex Interpolate(const RoomVertex& a, const RoomVertex& b, float t)
{
  return {a.point + (b.point - a.point) * t, a.s + (b.s - a.s) * t, a.t + (b.t - a.t) * t};
}

// Splits a triangle along its longest edge in texture repeats
// until no edge spans more than maxRepeats. The GS interpolates S,
// T and Q with less precision than PCSX2. A long polygon that covers dozens of
// repeats then samples the wrong texels toward its far end. Camera-space
// midpoints are exact because position and mapping are both affine.
template <typename Vertex, typename Emit>
void SubdivideByRepeats(const Vertex* corners, float width, float height, float maxRepeats,
                        Emit& emit)
{
  struct Pending { Vertex v[3]; int depth; };
  Pending stack[MaxSubdivisionDepth + 2];
  int top = 0;
  stack[top++] = {{corners[0], corners[1], corners[2]}, 0};
  while (top) {
    Pending item = stack[--top];
    int longest = -1;
    float span = maxRepeats;
    if (maxRepeats > 0.0f && item.depth < MaxSubdivisionDepth) {
      for (int edge = 0; edge < 3; ++edge) {
        const auto& a = item.v[edge];
        const auto& b = item.v[(edge + 1) % 3];
        const float edgeSpan = std::max(fabsf(a.s - b.s) / width, fabsf(a.t - b.t) / height);
        if (edgeSpan > span) {
          span = edgeSpan;
          longest = edge;
        }
      }
    }
    if (longest < 0) {
      emit(item.v);
      continue;
    }
    const int next = (longest + 1) % 3;
    const int opposite = (longest + 2) % 3;
    const auto middle = Interpolate(item.v[longest], item.v[next], 0.5f);
    stack[top++] = {{item.v[longest], middle, item.v[opposite]}, item.depth + 1};
    stack[top++] = {{middle, item.v[next], item.v[opposite]}, item.depth + 1};
  }
}

void TraceRampRepeats(const DrawSurface& surface)
{
  static bool traced = false;
  if (traced || surface.mesh.empty()) return;
  traced = true;
  const auto& material = *surface.material;
  float minS = 1e30f, maxS = -1e30f, minT = 1e30f, maxT = -1e30f;
  for (const auto& vertex : surface.mesh) {
    minS = std::min(minS, vertex.s / material.mexWidth);
    maxS = std::max(maxS, vertex.s / material.mexWidth);
    minT = std::min(minT, vertex.t / material.mexHeight);
    maxT = std::max(maxT, vertex.t / material.mexHeight);
  }
  // Repeats are printed in thousandths to avoid relying on float printf.
  TraceRoom("SSPS2 RAMP UV: %ux%u mex=%dx%d s=[%d,%d] t=[%d,%d] milli-repeats, %u vertices, recenter=%d",
            static_cast<unsigned>(material.texture.Width), static_cast<unsigned>(material.texture.Height),
            static_cast<int>(material.mexWidth), static_cast<int>(material.mexHeight),
            static_cast<int>(minS * 1000), static_cast<int>(maxS * 1000),
            static_cast<int>(minT * 1000), static_cast<int>(maxT * 1000),
            static_cast<unsigned>(surface.mesh.size()),
            UvModes[uvMode].recenter ? 1 : 0);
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

} // namespace

void BeginRoomFrame()
{
  roomUsedVu1Projection = false;
}

bool RoomUsedVu1Projection()
{
  return roomUsedVu1Projection;
}

std::size_t CacheCourtyardRamp(std::vector<DrawSurface>& surfaces, std::size_t bytesAvailable)
{
#if defined(SSPS2_RAMP_LIBRW)
  const auto& mode = librwRampMode;
#else
  const auto& mode = UvModes[0];
#endif
  std::size_t cachedBytes = 0;
  for (auto& surface : surfaces) {
    if (!IsCourtyardRampFloor(surface) || surface.mesh.empty() || !surface.centeredMesh.empty()) continue;
    auto& material = *surface.material;
    if (!material.texture.Width) DecodeTexture(material, false);
    const auto width = material.mexWidth;
    const auto height = material.mexHeight;
    const float maxRepeats = MaxRepeatsFor(material.texture, mode);
    const float texelsPerS = material.texture.Width / width;
    const float texelsPerT = material.texture.Height / height;
    std::vector<RoomVertex> baked;
    bool fits = true;
    const auto emit = [&](RoomVertex* corners) {
      if (!fits) return;
      RecenterRepeats(corners, 3, width, height, mode);
      for (int i = 0; i < 3; ++i) {
        if (fabsf(corners[i].s) * texelsPerS > mode.texelCap
            || fabsf(corners[i].t) * texelsPerT > mode.texelCap) {
          fits = false;
          return;
        }
      }
      if (baked.size() + 3 > (bytesAvailable - cachedBytes) / sizeof(RoomVertex)) {
        fits = false;
        return;
      }
      baked.insert(baked.end(), corners, corners + 3);
    };
    for (std::size_t i = 0; fits && i < surface.mesh.size(); i += 3) {
      SubdivideByRepeats(surface.mesh.data() + i, width, height, maxRepeats, emit);
    }
    const auto bytes = baked.capacity() * sizeof(RoomVertex);
    if (!fits || bytes > bytesAvailable - cachedBytes) continue;
    if (baked.empty()) continue;
    static bool traced = false;
    if (!traced) {
      TraceRoom("SSPS2 RAMP CACHE: %u -> %u triangles, bounded to %u texels (%s)",
                static_cast<unsigned>(surface.mesh.size() / 3),
                static_cast<unsigned>(baked.size() / 3), mode.texelCap, mode.centered ? "centered" : "nonnegative");
      traced = true;
    }
    surface.centeredMesh = std::move(baked);
    cachedBytes += bytes;
  }
  return cachedBytes;
}

void CycleUvMode(int direction)
{
  uvMode = (uvMode + direction + UvModeCount) % UvModeCount;
  TraceRoom("SSPS2 UV MODE: %s", UvModes[uvMode].label);
}

const char* UvModeLabel()
{
#if defined(SSPS2_RAMP_LIBRW)
  if (uvMode == 0) return librwRampMode.label;
#endif
  return UvModes[uvMode].label;
}

namespace {
// Trace lines are kept in RAM and written to the memory card only on request,
// because memory card writes block the game for a noticeable time.
constexpr std::size_t TraceLogBytes = 48 * 1024;
char traceLog[TraceLogBytes];
std::size_t traceLogUsed = 0;
bool traceLogDirty = false;
const char* traceLogPath = nullptr;

void AppendTraceLog(const char* line)
{
  const std::size_t length = std::min(std::strlen(line), TraceLogBytes / 4);
  if (traceLogUsed + length + 1 > TraceLogBytes) {
    // Drop the oldest half, cut at a line boundary.
    const char* keep = traceLog + traceLogUsed / 2;
    const void* newline = std::memchr(keep, '\n', traceLog + traceLogUsed - keep);
    keep = newline ? static_cast<const char*>(newline) + 1 : traceLog + traceLogUsed;
    traceLogUsed = static_cast<std::size_t>(traceLog + traceLogUsed - keep);
    std::memmove(traceLog, keep, traceLogUsed);
  }
  std::memcpy(traceLog + traceLogUsed, line, length);
  traceLogUsed += length;
  traceLog[traceLogUsed++] = '\n';
  traceLogDirty = true;
}
} // namespace

void TraceRoom(const char* format, ...)
{
  char line[256];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  sio_puts(line);
  AppendTraceLog(line);
}

void SetTraceLogFile(const char* path)
{
  traceLogPath = path;
}

bool FlushTraceLog()
{
  if (!traceLogPath || !traceLogDirty) return false;
  FILE* const file = std::fopen(traceLogPath, "wb");
  if (!file) {
    char message[96];
    snprintf(message, sizeof(message), "SSPS2 LOG: could not open %s (errno %d)", traceLogPath, errno);
    sio_puts(message);
    traceLogPath = nullptr;
    return false;
  }
  const bool written = std::fwrite(traceLog, 1, traceLogUsed, file) == traceLogUsed;
  const bool closed = std::fclose(file) == 0;
  traceLogDirty = !(written && closed);
  if (traceLogDirty) sio_puts("SSPS2 LOG: memory card write failed");
  return !traceLogDirty;
}

namespace {
RoomVideoMode roomVideoMode = RoomVideoMode::Standard;
}

void SetRoomVideoMode(RoomVideoMode mode)
{
  roomVideoMode = mode;
}

RoomGraphics InitRoomGraphics(int oneshotBytes, int persistentBytes)
{
  GSGLOBAL* const gs = gsKit_init_global_custom(oneshotBytes, persistentBytes);
  if (!gs) throw "could not allocate GS state";
  RoomGraphics context(gs, gsKit_deinit_global);
  if (roomVideoMode == RoomVideoMode::HalfResolution) {
    gs->Width /= 2;
    gs->Height /= 2;
  } else if (roomVideoMode == RoomVideoMode::Progressive480) {
    gs->Mode = GS_MODE_DTV_480P;
    gs->Interlace = GS_NONINTERLACED;
    gs->Field = GS_FRAME;
    gs->Width = 640;
    gs->Height = 448;
  }
  TraceRoom("SSPS2 VIDEO: %ux%u framebuffer, %s output",
            static_cast<unsigned>(gs->Width), static_cast<unsigned>(gs->Height),
            gs->Mode == GS_MODE_DTV_480P ? "480p" : gs->Mode == GS_MODE_PAL ? "576i" : "480i");
  gs->PSM = GS_PSM_CT16;
  gs->PSMZ = GS_PSMZ_16;
  gs->ZBuffering = GS_SETTING_ON;
  gs->PrimAlphaEnable = GS_SETTING_OFF;
  dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
              D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
  dmaKit_chan_init(DMA_CHANNEL_GIF);
  gsKit_init_screen(gs);
  if (roomVideoMode == RoomVideoMode::HalfResolution) {
    // Match the standard display width. gsKit's integer magnification would
    // otherwise make the half-width framebuffer fill more of the TV raster.
    const int standardWidth = gs->Width * 2;
    const int displayWidth = gs->DW / standardWidth * standardWidth;
    gs->StartX += (gs->DW - displayWidth) / 2;
    gs->DW = displayWidth;
    gs->MagH = displayWidth / gs->Width - 1;
    gsKit_set_display_offset(gs, 0, 0);
  }
  gsKit_mode_switch(gs, GS_ONESHOT);
  gsKit_set_test(gs, GS_ATEST_OFF);
  gsKit_set_test(gs, GS_ZTEST_ON);
  gsKit_set_clamp(gs, GS_CMODE_REPEAT);
  gsKit_TexManager_init(gs);
  gsKit_TexManager_setmode(gs, ETM_INLINE);
  return context;
}

CameraTransform MakeRoomCamera(GSGLOBAL* gs, const FLOAT3D& eye, float heading, float pitch)
{
  const float yaw = heading * DegreesToRadians;
  pitch *= DegreesToRadians;
  return {eye,
          {cosf(yaw), 0, sinf(yaw)},
          {-sinf(yaw) * sinf(pitch), cosf(pitch), cosf(yaw) * sinf(pitch)},
          {sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch)},
          (gs->Width * 0.5f) / HorizontalHalfTangent};
}

namespace {

RoomTexture* FindRoomTexture(const CTFileName& name,
                             std::vector<std::unique_ptr<RoomTexture>>& materials, bool preserveAlpha)
{
#if defined(SSPS2_COURTYARD_DIRECT16)
  const auto format = preserveAlpha ? GS_PSM_CT32 : GS_PSM_CT16;
  if (stricmp(name, "Textures/Levels/Hatshepsut/Floor1.tex") == 0) {
    TraceRoom("SSPS2 TEXTURE DIAGNOSTIC: ramp uses direct 16-bit color");
  }
#else
  const auto format = preserveAlpha ? GS_PSM_CT32 :
      (courtyard::UsesPalette(name) ? GS_PSM_T8 : GS_PSM_CT16);
#endif
  const auto existing = std::find_if(materials.begin(), materials.end(),
      [&](const std::unique_ptr<RoomTexture>& m) { return m->filename == name && m->texture.PSM == format; });
  if (existing != materials.end()) return existing->get();
  auto material = std::make_unique<RoomTexture>();
  material->filename = name;
  material->texture.PSM = format;
  materials.push_back(std::move(material));
  return materials.back().get();
}

} // namespace

RoomTexture* FindOrDecodeTexture(const CTFileName& name,
                                 std::vector<std::unique_ptr<RoomTexture>>& materials,
                                 bool preserveAlpha)
{
  auto* material = FindRoomTexture(name, materials, preserveAlpha);
  if (!material->pixels && !material->texture.Vram) DecodeTexture(*material, preserveAlpha);
  return material;
}

std::vector<DrawSurface> LoadSurfaces(CBrushSector& room, const RoomBrushTransform& transform,
                                      std::vector<std::unique_ptr<RoomTexture>>& materials,
                                     RoomTextureName textureName, bool deferTextures)
{
  std::vector<DrawSurface> surfaces;
  FOREACHINSTATICARRAY(room.bsc_abpoPolygons, CBrushPolygon, polygon) {
    if (polygon->bpo_ulFlags & (BPOF_INVISIBLE | BPOF_PORTAL)
        || polygon->bpo_aiTriangleElements.Count() < 3) continue;
    const CBrushPolygonTexture& layer = polygon->bpo_abptTextures[0];
    const auto* name = textureName(layer);
    if (!name) continue;
    CMappingVectors basis;
    basis.FromPlane_DOUBLE(polygon->bpo_pbplPlane->GetPreciseRelative());
    RoomTexture* const material = deferTextures ? FindRoomTexture(*name, materials, false)
                                                : FindOrDecodeTexture(*name, materials);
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

void EnsureRoomQueueSpace(GSGLOBAL* gs, std::size_t bytes)
{
  const auto* queue = gs->CurQueue;
  const auto end = reinterpret_cast<std::uintptr_t>(queue->pool_max[queue->dbuf]);
  const auto cursor = reinterpret_cast<std::uintptr_t>(queue->pool_cur);
  // Keep room for gsKit's DMA tags, state packets and finish marker.
  if (end - cursor < bytes + 512) gsKit_queue_exec(gs);
}

namespace {

constexpr int VerticesPerBatch = 192;

void SetSurfaceAlphaTest(GSGLOBAL* gs, bool enabled)
{
  EnsureRoomQueueSpace(gs, 0);
  // gsKit selects RGBA texture sampling with PrimAlphaEnable. Use source
  // replacement blending so pixels that pass the alpha test stay opaque.
  gs->PrimAlphaEnable = enabled ? GS_SETTING_ON : GS_SETTING_OFF;
  if (enabled) {
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 2, 2, 0x80), GS_SETTING_OFF);
    gs->Test->ATST = 5;  // greater than or equal
    gs->Test->AREF = 0x40;
    gs->Test->AFAIL = 0;  // keep both color and depth
  }
  gsKit_set_test(gs, enabled ? GS_ATEST_ON : GS_ATEST_OFF);
}

bool BindRoomTexture(GSGLOBAL* gs, RoomTexture& material)
{
  auto& texture = material.texture;
  if (!material.pixels && !texture.Vram) DecodeTexture(material, texture.PSM == GS_PSM_CT32);
  EnsureRoomQueueSpace(gs, 0);
  const bool uploaded = gsKit_TexManager_bind(gs, &texture) != 0;
  if (!texture.Vram) throw "room texture could not be uploaded to the GS";
  return uploaded;
}

void SubmitRoomVertices(GSGLOBAL* gs, GSTEXTURE& texture, int count,
                        const GSPRIMSTQPOINT* vertices)
{
  EnsureRoomQueueSpace(gs, count * sizeof(*vertices));
  gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &texture, count, vertices);
}

} // namespace

static unsigned ProjectRoomImpl(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces,
                     const CameraPlane* aperture, int apertureCount,
                     RoomDepth layer, float nearClip, RoomOutput output, bool courtyardRamp)
{
  const float horizontalHalfTangent = (gs->Width * 0.5f) / camera.focal;
  const float verticalHalfTangent = (gs->Height * 0.5f) / camera.focal;
  int depthBase = ForegroundDepth;
  int depthMax = ViewModelDepth - 1;
  if (layer == RoomDepth::Background) {
    depthBase = 1;
    depthMax = ForegroundDepth - 1;
  } else if (layer == RoomDepth::ViewModel) {
    depthBase = ViewModelDepth;
    depthMax = 65535;
  }
  const int depthRange = depthMax - depthBase;
  unsigned triangles = 0;
  GSPRIMSTQPOINT batch[VerticesPerBatch];
  for (auto& surface : surfaces) {
    RoomTexture& material = *surface.material;
    int used = 0;
    bool bound = false;
    const bool useCourtyard = courtyardRamp && IsCourtyardRampFloor(surface);
    const bool useBaked = useCourtyard && uvMode == 0 && !surface.centeredMesh.empty();
    const auto& mesh = useBaked ? surface.centeredMesh : surface.mesh;
#if defined(SSPS2_RAMP_LIBRW)
    const auto& mode = useCourtyard && uvMode == 0 ? librwRampMode : UvModes[uvMode];
#else
    const auto& mode = UvModes[uvMode];
#endif
#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
    CaptureCourtyardSurface(camera, surface, layer, useBaked);
#endif
#if defined(SSPS2_RAMP_XGKICK)
    if (useCourtyard && (useBaked || UvModes[uvMode].texelCap == 0)
        && courtyard_xgkick::state != courtyard_xgkick::State::Failed
        && mesh.size() <= courtyard_xgkick::MaxVertices) {
      BindRoomTexture(gs, material);
      bound = true;
      TraceRampRepeats(surface);
      if (courtyard_xgkick::DrawMesh(gs, material, mesh, camera, nearClip, depthBase, depthRange)
          == courtyard_xgkick::Projection::Drawn) {
        roomUsedVu1Projection = true;
        if (useBaked) {
          static bool traced = false;
          if (!traced) {
            TraceRoom("SSPS2 XGKICK: projected cached centered ramp (%u vertices)",
                      static_cast<unsigned>(mesh.size()));
            traced = true;
          }
        }
        triangles += mesh.size() / 3;
        continue;
      }
    }
#elif defined(SSPS2_RAMP_LIBRW)
    courtyard_librw::TriangleMask librwDrawn;
    if (useBaked) {
      BindRoomTexture(gs, material);
      bound = true;
      TraceRampRepeats(surface);
      const unsigned count = courtyard_librw::Draw(gs, material, mesh, camera,
          nearClip, horizontalHalfTangent, verticalHalfTangent, depthBase, depthRange, librwDrawn);
      if (count) {
        roomUsedVu1Projection = true;
        triangles += count;
        if (count == mesh.size() / 3) continue;
      }
    }
#elif defined(SSPS2_RAMP_READBACK)
    FLOAT3D transformed[courtyard_vu1::MaxVertices];
    const bool useVu = useCourtyard && courtyard_vu1::Transform(mesh, camera, transformed);
#endif
    const auto submit = [&]() {
      if (!bound) {
        BindRoomTexture(gs, material);
        if (surface.alphaTest) SetSurfaceAlphaTest(gs, true);
        bound = true;
      }
#if defined(SSPS2_RAMP_XGKICK)
      if (!useCourtyard || !courtyard_xgkick::Draw(gs, material.texture, used, batch))
#endif
        SubmitRoomVertices(gs, material.texture, used, batch);
      used = 0;
    };
    for (std::size_t element = 0; element < mesh.size(); element += 3) {
#if defined(SSPS2_RAMP_LIBRW)
      if (element / 3 < librwDrawn.size() && librwDrawn[element / 3]) continue;
#endif
      CameraVertex vertices[MaxClippedVertices];
      for (int i = 0; i < 3; ++i) {
        const auto& vertex = mesh[element + i];
#if defined(SSPS2_RAMP_READBACK)
        const FLOAT3D v = useVu ? transformed[element + i] : camera.ToCamera(vertex.point - camera.eye);
#else
        const FLOAT3D v = camera.ToCamera(vertex.point - camera.eye);
#endif
        vertices[i] = {v(1), v(2), v(3), vertex.s, vertex.t};
      }
      const int count = ClipTriangle(vertices, nearClip, horizontalHalfTangent,
                                     verticalHalfTangent, aperture, apertureCount);
      if (count < 3) continue;
      if (!material.texture.Width) DecodeTexture(material, material.texture.PSM == GS_PSM_CT32);
      if (courtyardRamp) TraceRampRepeats(surface);
      const auto emit = [&](CameraVertex* corners) {
        if (!useBaked) {
          RecenterRepeats(corners, 3, material.mexWidth, material.mexHeight, mode);
        }
        GSPRIMSTQPOINT projected[3];
        for (int i = 0; i < 3; ++i) {
          const auto& v = corners[i];
          const float q = 1.0f / v.z;
          const float x = gs->Width * 0.5f + camera.focal * v.x * q;
          const float y = gs->Height * 0.5f - camera.focal * v.y * q;
          const int depth = depthBase + static_cast<int>(Clamp(nearClip * q, 0.0f, 1.0f) * depthRange);
          projected[i].xyz2 = vertex_to_XYZ2(gs, x, y, depth);
          projected[i].rgbaq = color_to_RGBAQ(0x80, 0x80, 0x80, 0x80, q);
          projected[i].stq = vertex_to_STQ(v.s * q / material.mexWidth, v.t * q / material.mexHeight);
        }
        for (const auto& vertex : projected) {
          if (output == RoomOutput::Immediate) {
            batch[used++] = vertex;
          } else {
            surface.vertices.push_back(vertex);
          }
        }
        if (output == RoomOutput::Immediate && used == VerticesPerBatch) submit();
        ++triangles;
      };
      const float maxRepeats = useBaked ? 0.0f : MaxRepeatsFor(material.texture, mode);
      for (int i = 1; i + 1 < count; ++i) {
        CameraVertex corners[3] = {vertices[0], vertices[i], vertices[i + 1]};
        if (maxRepeats > 0.0f) {
          SubdivideByRepeats(corners, material.mexWidth, material.mexHeight, maxRepeats, emit);
        } else {
          emit(corners);
        }
      }
    }
    if (used != 0) submit();
    if (bound && surface.alphaTest) SetSurfaceAlphaTest(gs, false);
  }
  return triangles;
}

unsigned ProjectRoom(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces,
                     const CameraPlane* aperture, int apertureCount,
                     RoomDepth layer, float nearClip, RoomOutput output)
{
  return ProjectRoomImpl(gs, camera, surfaces, aperture, apertureCount, layer, nearClip, output, false);
}

unsigned ProjectCourtyardRamp(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces)
{
  return ProjectRoomImpl(gs, camera, surfaces, nullptr, 0, RoomDepth::World, 0.12f,
                         RoomOutput::Immediate, true);
}

unsigned DrawRoomSurfaces(GSGLOBAL* gs, std::vector<DrawSurface>& surfaces)
{
  unsigned uploads = 0;
  for (auto& surface : surfaces) {
    if (surface.vertices.empty()) continue;
    auto& texture = surface.material->texture;
    uploads += BindRoomTexture(gs, *surface.material);
    if (surface.alphaTest) SetSurfaceAlphaTest(gs, true);
    for (std::size_t offset = 0; offset < surface.vertices.size(); offset += VerticesPerBatch) {
      const auto count = std::min(surface.vertices.size() - offset, std::size_t(VerticesPerBatch));
      SubmitRoomVertices(gs, texture, count, surface.vertices.data() + offset);
    }
    if (surface.alphaTest) SetSurfaceAlphaTest(gs, false);
  }
  return uploads;
}

unsigned TextureBytes(const RoomScene& scene)
{
  unsigned bytes = 0;
  for (const auto& m : scene.materials) {
    if (m->pixels) bytes += gsKit_texture_size(m->texture.Width, m->texture.Height, m->texture.PSM);
  }
  return bytes;
}

void ReleaseUploadedRoomTextures(RoomScene& scene)
{
  bool waited = false;
  for (const auto& material : scene.materials) {
    if (!material->pixels || !material->texture.Vram) continue;
    // Texture packets reference EE pixels until the GIF DMA finishes.
    if (!waited) {
      dmaKit_wait_fast();
      waited = true;
    }
    material->texture.Mem = nullptr;
    material->texture.Clut = nullptr;
    material->pixels.reset();
  }
}

void LoadRoomRegion(GSGLOBAL* gs, const CBrushArchive& archive, const RoomBrushTransform& transform,
                    INDEX center, bool usePortals, RoomScene& scene, RoomTextureName textureName,
                    bool deferTextures)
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
      scene.meshes.push_back({sector, LoadSurfaces(*archive.ba_apbsc[sector], transform, scene.materials,
                                                  textureName, deferTextures)});
    }
  }
  if (usePortals) {
    TraceRoom("SSPS2 REGION: sector %ld, %lu sectors, %lu textures, %u texture bytes",
          static_cast<long>(center), static_cast<unsigned long>(scene.meshes.size()),
          static_cast<unsigned long>(scene.materials.size()), TextureBytes(scene));
  }
}

unsigned ProjectRoomRegion(GSGLOBAL* gs, const CameraTransform& camera, INDEX center,
                           RoomScene& scene, unsigned& throughPortal, RoomOutput output)
{
  throughPortal = 0;
  for (auto& mesh : scene.meshes) {
    for (auto& surface : mesh.surfaces) surface.vertices.clear();
  }
  const auto project = [&](INDEX sector, const CameraPlane* planes, int count) {
    auto mesh = std::find_if(scene.meshes.begin(), scene.meshes.end(),
                             [&](const RoomMesh& room) { return room.sector == sector; });
    return mesh == scene.meshes.end() ? 0u : ProjectRoom(gs, camera, mesh->surfaces, planes, count,
                                                       RoomDepth::World, 0.12f, output);
  };
  const unsigned origin = project(center, nullptr, 0);
  const float horizontal = gs->Width * 0.5f / camera.focal;
  const float vertical = gs->Height * 0.5f / camera.focal;
  for (const auto& door : scene.portals) {
    if (door.from != center || !PortalMightBeVisible(door, camera, horizontal, vertical, nullptr, 0)) continue;
    CameraPlane aperture[MaxAperturePlanes];
    const int count = PortalAperture(door, camera, aperture);
    throughPortal += project(door.to, aperture, count);
    for (const auto& next : scene.portals) {
      if (next.from != door.to || next.to == center
          || !PortalMightBeVisible(next, camera, horizontal, vertical, aperture, count)) continue;
      const int nextCount = PortalAperture(next, camera, aperture + count);
      throughPortal += project(next.to, aperture, count + nextCount);
    }
  }
  return origin + throughPortal;
}

unsigned DrawMeshes(GSGLOBAL* gs, std::vector<RoomMesh>& meshes)
{
  unsigned uploads = 0;
  for (auto& mesh : meshes) uploads += DrawRoomSurfaces(gs, mesh.surfaces);
  return uploads;
}

#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
#include "experiments/librw/courtyard-capture.inl"
#endif
