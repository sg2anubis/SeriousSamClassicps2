#include <Engine/StdH.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/FileSystem.h>
#include <Engine/Base/Input.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Timer.h>
#include <Engine/Base/Unzip.h>
#include <Engine/Base/Dreamcast/DCEvents.h>
#include <Engine/Brushes/Brush.h>
#include <Engine/Brushes/BrushArchive.h>
#include <Engine/Graphics/Color.h>
#include <Engine/Graphics/Texture.h>
#include <Engine/Templates/DynamicArray.cpp>
#include <Engine/Templates/StaticArray.cpp>

#include "room_render.h"
#include "pad_input.h"

#include <sifrpc.h>
#include <sio.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <gsTexManager.h>
#include <malloc.h>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace {

struct TextureReference {
  const CBrushPolygonTexture* layer;
  CTFileName filename;
};
std::vector<TextureReference> textureReferences;

struct RoomView {
  long sector;
  float x, y, z, yaw, pitch;
};

constexpr float DegreesToRadians = 3.14159265f / 180.0f;
constexpr float WalkRadius = 0.28f;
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
    input = std::make_unique<CInput>();
    input->Initialize();
    input->EnableInput(static_cast<HWND>(nullptr));
    if (!PS2PadPortOpen(0)) throw "could not open PS2 pad port 1";
  }

  RoomInput Read()
  {
    input->GetInput(FALSE);
    MSG msg;
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
        TraceRoom("SSPS2 PAD: menu received Escape");
      }
    }
    const auto pressed = [&](PS2PadButton button) { return input->GetButtonState(FIRST_JOYBUTTON + button); };
    const auto axis = [&](PS2PadAxis channel) { return input->GetAxisValue(FIRST_JOYAXIS + channel); };
    return {static_cast<float>(pressed(PS2Up) - pressed(PS2Down)) - axis(PS2LeftY),
            static_cast<float>(pressed(PS2R1) - pressed(PS2L1)) + axis(PS2LeftX),
            static_cast<float>(pressed(PS2Right) - pressed(PS2Left)) + axis(PS2RightX),
            -axis(PS2RightY), pressed(PS2Start) != 0};
  }

private:
  std::unique_ptr<CInput> input;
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

void SampleSoak(SoakStats& stats, const RoomScene& scene)
{
  stats.peakHeap = Max(stats.peakHeap, static_cast<long>(mallinfo().uordblks));
  stats.peakTextureBytes = Max(stats.peakTextureBytes, TextureBytes(scene));
}

unsigned ProjectScene(GSGLOBAL* gs, const RoomView& view, RoomScene& scene,
                      const RoomBrushTransform& backgroundViewer,
                      unsigned& throughPortal, unsigned& backgroundTriangles, unsigned& modelTriangles)
{
  const auto camera = MakeRoomCamera(gs, {view.x, view.y, view.z}, view.yaw, view.pitch);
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
      backgroundTriangles += ProjectRoom(gs, backgroundCamera, mesh.surfaces, nullptr, 0, RoomDepth::Background);
    }
  }
  return ProjectRoomRegion(gs, camera, view.sector, scene, throughPortal) + modelTriangles;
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
  const auto context = InitRoomGraphics();
  GSGLOBAL* const gs = context.get();
  RoomScene scene;
  for (const auto& placement : world.models) {
    auto mesh = ReadRoomModelMesh_t(placement);
    auto* material = FindOrDecodeTexture(placement.texture, scene.materials);
    TraceRoom("SSPS2 MODEL: entity %lu, %s, %lu opaque triangles",
          placement.id, static_cast<const char*>(placement.filename),
          static_cast<unsigned long>(mesh.size() / 3));
    RoomMesh object{-1, {}};
    object.surfaces.push_back({material, std::move(mesh), {}});
    scene.models.push_back(std::move(object));
  }
  for (const INDEX sector : world.BackgroundSectors()) {
    CBrushSector& background = *archive.ba_apbsc[sector];
    scene.background.push_back({sector, LoadSurfaces(background, world.Transform_t(background), scene.materials, FindTexture)});
  }
  const bool longRoute = mode == RoomMode::Route || mode == RoomMode::Soak;
  const bool usePortals = mode == RoomMode::Pad || mode == RoomMode::Tour || longRoute;
  LoadRoomRegion(gs, archive, transform, view.sector, usePortals, scene, FindTexture);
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
        TraceRoom("SSPS2 PORTAL: crossed %ld -> %ld at %.2f %.2f %.2f",
              before, view.sector, view.x, view.y, view.z);
        dmaKit_wait_fast();
        LoadRoomRegion(gs, archive, transform, view.sector, usePortals, scene, FindTexture);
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
    if (frame == 0) TraceRoom("SSPS2 ROOM: presenting %s sector %ld, %u triangles, %lu textures",
                          static_cast<const char*>(world.name), view.sector, triangles,
                          static_cast<unsigned long>(scene.meshes.front().surfaces.size()));
    if (frame == 0 && !scene.background.empty()) {
      TraceRoom("SSPS2 SKY: anchored background renders %u triangles", backgroundTriangles);
    }
    if (frame == 0 && !scene.models.empty()) {
      TraceRoom("SSPS2 MODEL: presenting %u triangles from placed models", modelTriangles);
    }
    if (mode == RoomMode::Tour && (frame == 0 || frame == 120 || frame == 285)) {
      TraceRoom("SSPS2 PORTAL: frame %d sector %ld, %u triangles (%u through portals)",
            frame, view.sector, triangles, throughPortal);
    }
    if (longRoute && frame == 600) {
      TraceRoom("SSPS2 ROUTE: frame %d sector %ld, %u triangles (%u through portals)",
            frame, view.sector, triangles, throughPortal);
    }
    if (mode == RoomMode::Script && (frame == 120 || frame == 299 || frame == 350)) {
      TraceRoom("SSPS2 WALK: frame %d at %.2f %.2f %.2f, yaw %.1f, %u blocked steps, %u triangles",
            frame, view.x, view.y, view.z, view.yaw, blocked, triangles);
    }
  }
  gsKit_finish();
  if (stats) {
    CTimerValue elapsed = _pTimer->GetHighPrecisionTimer() - started;
    stats->renderMilliseconds = static_cast<long>(elapsed.GetMilliseconds());
  }
  for (const auto& material : scene.materials) gsKit_TexManager_free(gs, &material->texture);
  if (mode == RoomMode::Still) TraceRoom("SSPS2 ROOM: rendered 180 frames");
  if (mode == RoomMode::Pad) {
    TraceRoom("SSPS2 PAD: exit at %.2f %.2f %.2f, yaw %.1f", view.x, view.y, view.z, view.yaw);
  }
  if (mode == RoomMode::Script) {
    if (!blocked || hypotf(view.x - start.x, view.z - start.z) < 1.0f || !triangles
        || !InsideRoom(room, view.x, view.y, view.z)) {
      throw "walk must move, hit a wall and finish inside with visible geometry";
    }
    TraceRoom("SSPS2 WALK: PASS, %u blocked steps across %d frames", blocked, frames);
  }
  if (mode == RoomMode::Tour) {
    if (!initialPortalTriangles || view.sector != 18 || start.sector != 3 || !triangles
        || !InsideRoom(*archive.ba_apbsc[view.sector], view.x, view.y, view.z)) {
      throw "tour must see the next sector and finish inside sector 18";
    }
    TraceRoom("SSPS2 PORTAL: PASS, %d frames", frames);
  }
  if (longRoute) {
    if (view.sector != 6 || start.sector != 3 || !triangles
        || !InsideRoom(*archive.ba_apbsc[view.sector], view.x, view.y, view.z)) {
      throw "route must leave the starting neighborhood and finish inside sector 6";
    }
    TraceRoom("SSPS2 ROUTE: PASS, %d frames", frames);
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
        TraceRoom("SSPS2 ROOM: %s", static_cast<const char*>(world.name));
        TraceRoom("SSPS2 ROOM: archive loaded, %ld brushes and %lu texture references",
              static_cast<long>(world.brushes.ba_abrBrushes.Count()),
              static_cast<unsigned long>(textureReferences.size()));
        DrawRoom(world, GetView(mode, level), mode, mode == RoomMode::Soak ? &stats : nullptr);
      }
      textureReferences.clear();
      if (mode == RoomMode::Soak) {
        totalRenderMilliseconds += stats.renderMilliseconds;
        const long retained = mallinfo().uordblks;
        TraceRoom("SSPS2 SOAK: cycle %d, %ld ms, EE peak sample %ld B, retained %ld B, texture peak %u B, %u uploads",
              cycle, stats.renderMilliseconds, stats.peakHeap, retained, stats.peakTextureBytes, stats.uploads);
        if (cycle == cycles && retained > previousRetained) throw "EE heap grew after the warm reload";
        previousRetained = retained;
      }
    }
    if (mode == RoomMode::Soak) {
      if (totalRenderMilliseconds < 60000) throw "soak did not reach 60 seconds of rendering";
      TraceRoom("SSPS2 SOAK: PASS, %d load/unload cycles, %d frames, %ld rendering ms",
            cycles, cycles * SoakFrames, totalRenderMilliseconds);
    }
  } catch (const char* error) {
    TraceRoom("SSPS2 ROOM: FAIL, %s", error);
    result = 1;
  }
  _pTimer = nullptr;
  textureReferences.clear();
  CTStream::DisableStreamHandling();
  delete _pFileSystem;
  _pFileSystem = nullptr;
  return result;
}
