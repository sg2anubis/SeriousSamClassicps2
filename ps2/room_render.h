#pragma once

#include "room_world.h"

#include <gsKit.h>
#include <cstdlib>
#include <memory>
#include <vector>

class CBrushPolygonTexture;
class CWorld;
class CTextureData;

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
  bool HasPixels() const { return pixels != nullptr; }
  bool shadeDetail = false;
  unsigned pixelBytes = 0;
  unsigned lastUsed = 0;
  bool swizzled = false;
  bool keepFont = false;
  const char* uploadSource = "unknown";
  const char* tracedSource = nullptr;
  u32 tracedVram = 0;
  u32 tracedClut = 0;
  u64 tracedFormat = 0;
  u64 tracedSourceState = 0;

  float effectTick = -1.0f;
  bool effectUploadPending = false;
  bool fireFailureLogged = false;
  float mexWidth = 1.0f;
  float mexHeight = 1.0f;
};

struct BrushMaterialStyle {
  const CWorld* world = nullptr;
  COLOR tint = 0xffffffffu;
  unsigned layer = 0;
  unsigned blend = 0;
  unsigned scroll = 0;
  unsigned clamp = 0;
  unsigned shadowBlend = 0;
  COLOR staticShade = 0x808080ff;

  bool operator==(const BrushMaterialStyle& other) const
  {
    return world == other.world && tint == other.tint && layer == other.layer
      && blend == other.blend && scroll == other.scroll && clamp == other.clamp
      && shadowBlend == other.shadowBlend && staticShade == other.staticShade;
  }
};

#ifdef SSPS2_VU1_BUFFER_TEST
struct alignas(16) RoomVifVertex {
  u32 words[16];
};
#endif

struct DrawSurface {
  RoomTexture* material;
  std::vector<RoomVertex> mesh;
  std::vector<GSPRIMSTQPOINT> vertices;
  bool alphaTest = false;
  std::vector<RoomVertex> centeredMesh;
  BrushMaterialStyle style;
#ifdef SSPS2_VU1_BUFFER_TEST
  std::vector<RoomVifVertex> packedRamp;
  float packedRampWidth = 0;
  float packedRampHeight = 0;
#endif
};

struct PortalEdge {
  FLOAT3D start, end, inward;
};

struct RoomPortal {
  INDEX from, to;
  FLOAT3D center, inward;
  std::vector<PortalEdge> edges;
};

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
  std::vector<INDEX> visibleSectors;
};

constexpr int MaxPortalEdges = 8;
constexpr int MaxAperturePlanes = 2 * (1 + MaxPortalEdges);

using RoomGraphics = std::unique_ptr<GSGLOBAL, decltype(&gsKit_deinit_global)>;
using RoomTextureName = const CTFileName* (*)(const CBrushPolygonTexture&);
enum class RoomDepth { Background, World, ViewModel };
enum class RoomOutput { Cached, Immediate };
enum class BrushLayers { Base, Layered, Background };

// Cycles the texture-coordinate hardware diagnostic and names the active mode.
void CycleUvMode(int direction);
const char* UvModeLabel();
void BeginRoomFrame(INDEX sector = -1, bool sampleLighting = false, bool unlitTemple = false);
void TraceRoomLighting(COLOR ambient, bool effectsLite, unsigned flareSources);
void TraceSkippedTexture(const char* name, const char* reason);
void EnableRoomDiagnostics(bool verbose);
bool RoomDiagnosticsVerbose();
bool RoomDiagnosticsEnabled();
bool RoomUsedVu1Projection();
void TrimPackedRoomZone();
void ReservePackedRoomZone();
bool StartAsyncPackedRoomZone();
void PollAsyncPackedRoomZone();
unsigned ReadyPackedRoomZoneBytes();
unsigned PrefetchPackedRoomZone();
void ServiceSector33Prewarm();
void ClearSector33Prewarm();
void CapturePoolTextureRequests(bool capture);
void TracePoolTextureRequests();
struct RoomTextureTiming {
  unsigned fallbackUs, openUs, inputUs, bindUs, drainsUs, uploads;
};
void BeginRoomTextureTiming(bool sample);
RoomTextureTiming GetRoomTextureTiming();
void ClearPackedRoomPrefetch();
unsigned RoomTextureDecodes();
unsigned RoomTexturePackReads();
std::size_t CacheCourtyardRamp(std::vector<DrawSurface>& surfaces, std::size_t bytesAvailable);
void TraceRoom(const char* format, ...) __attribute__((format(printf, 1, 2)));
// Trace lines are also buffered in RAM. Once a path is set, FlushTraceLog
// rewrites the card snapshot or appends pending bytes through the USB writer.
void SetTraceLogFile(const char* path);
using TraceLogWriter = bool (*)(const char* data, std::size_t size);
void SetUsbTraceLogWriter(TraceLogWriter writer);
bool EnableAsyncTrace();
void ServiceTraceLog();
void TraceLogSummary();
extern bool ps2Swizzle;
extern bool ps2RoomVu1;
void TraceUploadSummary();
// A null reason drains the worker and writes synchronously at startup or exit.
bool FlushTraceLog(const char* usbBatch = nullptr);
unsigned TakeSuppressedTextureReuploads();
unsigned TakeTextureRecoveries();
void TraceExitStage(const char* stage);
enum class RoomVideoMode { Standard, HalfResolution, Progressive480 };
void SetRoomVideoMode(RoomVideoMode mode);
RoomGraphics InitRoomGraphics(int oneshotBytes = GS_RENDER_QUEUE_OS_POOLSIZE,
                              int persistentBytes = GS_RENDER_QUEUE_PER_POOLSIZE);
CameraTransform MakeRoomCamera(GSGLOBAL* gs, const FLOAT3D& eye, float heading, float pitch);
RoomTexture* FindOrDecodeTexture(const CTFileName& name,
                                 std::vector<std::unique_ptr<RoomTexture>>& materials,
                                 bool preserveAlpha = false);
RoomTexture* FindRoomFireTexture(CTextureData& source, RoomScene& scene);
bool UpdateRoomFireTexture(RoomTexture& material, CTextureData& source);
std::vector<DrawSurface> LoadSurfaces(CBrushSector& room, const RoomBrushTransform& transform,
                                     std::vector<std::unique_ptr<RoomTexture>>& materials,
                                     RoomTextureName textureName, bool deferTextures = false,
                                     BrushLayers layers = BrushLayers::Base);
unsigned ProjectRoom(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces,
                     const CameraPlane* aperture = nullptr, int apertureCount = 0,
                     RoomDepth layer = RoomDepth::World, float nearClip = 0.12f,
                     RoomOutput output = RoomOutput::Cached);
void SetRoomDepthWrite(GSGLOBAL* gs, bool enabled);
unsigned RoomDepthValue(RoomDepth layer, float nearClip, float reciprocalZ);
void EnsureRoomQueueSpace(GSGLOBAL* gs, std::size_t bytes);
unsigned DrawRoomSurfaces(GSGLOBAL* gs, std::vector<DrawSurface>& surfaces);

unsigned TextureBytes(const RoomScene& scene);
bool BindRoomTexture(GSGLOBAL* gs, RoomTexture& material);
void ReleaseUploadedRoomTextures(std::vector<std::unique_ptr<RoomTexture>>& materials, unsigned budget);
void ReleaseUploadedRoomTextures(RoomScene& scene);
void LoadRoomRegion(GSGLOBAL* gs, const CBrushArchive& archive, const RoomBrushTransform& transform,
                    INDEX center, bool usePortals, RoomScene& scene, RoomTextureName textureName,
                    bool deferTextures = false);
unsigned ProjectRoomRegion(GSGLOBAL* gs, const CameraTransform& camera, INDEX center,
                           RoomScene& scene, unsigned& throughPortal,
                           RoomOutput output = RoomOutput::Cached);
unsigned DrawMeshes(GSGLOBAL* gs, std::vector<RoomMesh>& meshes);
