#pragma once

#include "room_world.h"

#include <gsKit.h>
#include <cstdlib>
#include <memory>
#include <vector>

class CBrushPolygonTexture;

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
  bool alphaTest = false;
  std::vector<RoomVertex> centeredMesh;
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
};

constexpr int MaxPortalEdges = 8;
constexpr int MaxAperturePlanes = 2 * (1 + MaxPortalEdges);

using RoomGraphics = std::unique_ptr<GSGLOBAL, decltype(&gsKit_deinit_global)>;
using RoomTextureName = const CTFileName* (*)(const CBrushPolygonTexture&);
enum class RoomDepth { Background, World, ViewModel };
enum class RoomOutput { Cached, Immediate };

// Cycles the texture-coordinate hardware diagnostic and names the active mode.
void CycleUvMode(int direction);
const char* UvModeLabel();
void BeginRoomFrame();
bool RoomUsedVu1Projection();
std::size_t CacheCourtyardRamp(std::vector<DrawSurface>& surfaces, std::size_t bytesAvailable);
void TraceRoom(const char* format, ...) __attribute__((format(printf, 1, 2)));
// Trace lines are also buffered in RAM. Once a path is set, FlushTraceLog
// rewrites that file with the whole buffer; it blocks, so call it rarely.
void SetTraceLogFile(const char* path);
bool FlushTraceLog();
enum class RoomVideoMode { Standard, HalfResolution, Progressive480 };
void SetRoomVideoMode(RoomVideoMode mode);
RoomGraphics InitRoomGraphics(int oneshotBytes = GS_RENDER_QUEUE_OS_POOLSIZE,
                              int persistentBytes = GS_RENDER_QUEUE_PER_POOLSIZE);
CameraTransform MakeRoomCamera(GSGLOBAL* gs, const FLOAT3D& eye, float heading, float pitch);
RoomTexture* FindOrDecodeTexture(const CTFileName& name,
                                 std::vector<std::unique_ptr<RoomTexture>>& materials,
                                 bool preserveAlpha = false);
std::vector<DrawSurface> LoadSurfaces(CBrushSector& room, const RoomBrushTransform& transform,
                                     std::vector<std::unique_ptr<RoomTexture>>& materials,
                                     RoomTextureName textureName, bool deferTextures = false);
unsigned ProjectRoom(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces,
                     const CameraPlane* aperture = nullptr, int apertureCount = 0,
                     RoomDepth layer = RoomDepth::World, float nearClip = 0.12f,
                     RoomOutput output = RoomOutput::Cached);
void EnsureRoomQueueSpace(GSGLOBAL* gs, std::size_t bytes);
unsigned DrawRoomSurfaces(GSGLOBAL* gs, std::vector<DrawSurface>& surfaces);

unsigned TextureBytes(const RoomScene& scene);
void ReleaseUploadedRoomTextures(RoomScene& scene);
void LoadRoomRegion(GSGLOBAL* gs, const CBrushArchive& archive, const RoomBrushTransform& transform,
                    INDEX center, bool usePortals, RoomScene& scene, RoomTextureName textureName,
                    bool deferTextures = false);
unsigned ProjectRoomRegion(GSGLOBAL* gs, const CameraTransform& camera, INDEX center,
                           RoomScene& scene, unsigned& throughPortal,
                           RoomOutput output = RoomOutput::Cached);
unsigned DrawMeshes(GSGLOBAL* gs, std::vector<RoomMesh>& meshes);
