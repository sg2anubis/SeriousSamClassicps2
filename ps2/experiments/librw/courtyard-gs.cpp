#include <Engine/StdH.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Serial.h>
#include <Engine/Math/Vector.h>

#include "room_render.h"
#include "courtyard-replay.h"

#include <dmaKit.h>
#include <gsTexManager.h>
#include <malloc.h>
#include <sio.h>
#include <cstdio>

unsigned ProjectCourtyardRamp(GSGLOBAL*, const CameraTransform&, std::vector<DrawSurface>&);

class CGame;
CGame* _pGame = nullptr;

int main()
{
  sio_init(115200, 0, 0, 0, 0);
  auto graphics = InitRoomGraphics(2 * 1024 * 1024, 64 * 1024);
  auto* gs = graphics.get();
  std::vector<RoomTexture> textures(sizeof(replayTextures) / sizeof(replayTextures[0]));
  for (unsigned i = 0; i < textures.size(); ++i) {
    const auto& source = replayTextures[i];
    auto& dest = textures[i];
    auto& texture = dest.texture;
    texture.Width = source.width;
    texture.Height = source.height;
    texture.PSM = source.masked ? GS_PSM_CT32 : GS_PSM_CT16;
    texture.Filter = GS_FILTER_LINEAR;
    const unsigned count = source.width * source.height;
    dest.pixels.reset(static_cast<u32*>(memalign(128, gsKit_texture_size(
        source.width, source.height, texture.PSM))));
    if (!dest.pixels) return 1;
    texture.Mem = dest.pixels.get();
    auto* packed = reinterpret_cast<u16*>(texture.Mem);
    for (unsigned p = 0; p < count; ++p) {
      const unsigned c = source.pixels[p];
      if (source.masked) texture.Mem[p] = (c & 0x00ffffffu) | (((c >> 24) + 1) / 2 << 24);
      else packed[p] = ((c >> 3) & 0x1fu) | ((c >> 6) & 0x3e0u) | ((c >> 9) & 0x7c00u) | 0x8000u;
    }
  }

  std::vector<DrawSurface> sky, world, ramp;
  for (const auto& batch : replayBatches) {
    auto& target = batch.sky ? sky : batch.ramp ? ramp : world;
    target.emplace_back();
    auto& surface = target.back();
    surface.material = &textures[batch.material];
    surface.alphaTest = replayTextures[batch.material].masked != 0;
    surface.mesh.reserve(batch.vertexCount);
    for (unsigned v = 0; v < batch.vertexCount; ++v) {
      const auto& vertex = batch.vertices[v];
      surface.mesh.push_back({{vertex.x, vertex.y, vertex.z}, vertex.u, vertex.v});
    }
    if (batch.ramp) {
      surface.material->filename = CTFILENAME("Textures/Levels/Hatshepsut/Floor1.tex");
      surface.centeredMesh = surface.mesh;
    }
  }

  unsigned long long frameTicks = 0, submitTicks = 0;
  unsigned peakFrame = 0, peakSubmit = 0, projectedTriangles = 0, vuFrames = 0;
  for (unsigned frame = 0;; ++frame) {
    const unsigned frameStart = ReplayTicks();
    const auto pose = CameraAt(frame);
    const CameraTransform camera{{pose.x, 0, pose.z}, {pose.cosine, 0, -pose.sine},
                                 {0, 1, 0}, {pose.sine, 0, pose.cosine},
                                 gs->Width * 0.5f / viewX};
    auto skyCamera = camera;
    skyCamera.eye = FLOAT3D(0, 0, 0);
    BeginRoomFrame();
    gsKit_clear(gs, GS_SETREG_RGBAQ(37, 45, 57, 0x80, 0));
    unsigned triangles = ProjectRoom(gs, skyCamera, sky, nullptr, 0,
                                    RoomDepth::Background, 0.12f, RoomOutput::Immediate);
    triangles += ProjectRoom(gs, camera, world, nullptr, 0,
                             RoomDepth::World, 0.12f, RoomOutput::Immediate);
    triangles += ProjectCourtyardRamp(gs, camera, ramp);
    EnsureRoomQueueSpace(gs, 0);
    const unsigned submit = ReplayTicks() - frameStart;
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);
    if (frame >= WarmupFrames && frame < WarmupFrames + ReplayFrames) {
      const unsigned elapsed = ReplayTicks() - frameStart;
      frameTicks += elapsed;
      if (elapsed > peakFrame) peakFrame = elapsed;
      submitTicks += submit;
      if (submit > peakSubmit) peakSubmit = submit;
      projectedTriangles += triangles;
      if (RoomUsedVu1Projection()) ++vuFrames;
    }
    if (frame + 1 == WarmupFrames + ReplayFrames) {
      TraceRoom("COURTYARD GS: frames=%u frame_avg=%u frame_peak=%u submit_avg=%u submit_peak=%u projected_avg=%u ramp_vu_frames=%u",
                ReplayFrames, static_cast<unsigned>(frameTicks / ReplayFrames), peakFrame,
                static_cast<unsigned>(submitTicks / ReplayFrames),
                peakSubmit, projectedTriangles / ReplayFrames, vuFrames);
    }
    if (frame == WarmupFrames + ReplayFrames + 30) {
      TraceRoom("COURTYARD GS: steady");
    }
  }
}
