#pragma once

#include <bitset>

namespace courtyard_librw {

// The linked librw ELF supplies its default no-clip triangle-list program.
#include "courtyard_librw_program.h"

using courtyard_xgkick::Quad;
using courtyard_xgkick::GifQuad;
using courtyard_xgkick::FloatWord;
using courtyard_xgkick::State;

constexpr unsigned MaxTriangles = 256;
constexpr unsigned VerticesPerKick = 60;
constexpr unsigned InputSize = 4;
using TriangleMask = std::bitset<MaxTriangles>;

static_assert(sizeof(Program) % sizeof(Quad) == 0);
static_assert(OutputAddress >= VerticesPerKick * InputSize);
static_assert(OutputAddress + 1 + VerticesPerKick * 3 <= 0x3d0);

alignas(64) Quad packet[32 + MaxTriangles * 3 * InputSize +
                        (MaxTriangles * 3 / VerticesPerKick + 1) * 24];
State state = State::Uninitialized;

bool Fail(const char* reason)
{
  state = State::Failed;
  TraceRoom("SSPS2 LIBRW: EE ramp fallback (%s, VIF1=%08x GIF=%08x)",
            reason, VIF1_STAT, GIF_REG_STAT);
  return false;
}

bool Ready()
{
  if (state != State::Uninitialized) return state == State::Ready;
  if (!courtyard_xgkick::WaitIdle()) return Fail("VIF1 busy at startup");
  dmaKit_chan_init(DMA_CHANNEL_VIF1);
  VIF1_FBRST = VIF_SET_FBRST(1, 0, 0, 0);
  std::memcpy(packet, Program, sizeof(Program));
  if (!courtyard_xgkick::SendPacket(packet, sizeof(Program) / sizeof(Quad))) {
    return Fail("microprogram upload timed out");
  }
  state = State::Ready;
  return true;
}

Quad Floats(float x, float y, float z, float w)
{
  return {{FloatWord(x), FloatWord(y), FloatWord(z), FloatWord(w)}};
}

Quad Unpack(unsigned address, unsigned quads)
{
  return {{0, 0, 0, 0x6c000000u | (quads << 16) | address}};
}

bool InView(const CameraTransform& camera, const RoomVertex& vertex,
            float nearClip, float halfX, float halfY)
{
  const auto point = camera.ToCamera(vertex.point - camera.eye);
  return point(3) > nearClip && fabsf(point(1)) < point(3) * halfX
                             && fabsf(point(2)) < point(3) * halfY;
}

unsigned Draw(GSGLOBAL* gs, const RoomTexture& material, const std::vector<RoomVertex>& mesh,
              const CameraTransform& camera, float nearClip, float halfX, float halfY,
              float depthBase, float depthRange, u32 modulation, TriangleMask& drawn)
{
  const unsigned triangles = mesh.size() / 3;
  if (triangles == 0 || triangles > MaxTriangles || state == State::Failed) return 0;

  TriangleMask eligible;
  for (unsigned i = 0; i < triangles; ++i) {
    if (InView(camera, mesh[3 * i], nearClip, halfX, halfY)
        && InView(camera, mesh[3 * i + 1], nearClip, halfX, halfY)
        && InView(camera, mesh[3 * i + 2], nearClip, halfX, halfY)) {
      eligible.set(i);
    }
  }
  if (eligible.none() || !Ready()) return 0;
  courtyard_xgkick::FinishPath3(gs, material.texture);

  auto* write = packet;
  // Set the VIF input base. Upload the selected texture to the current GS
  // context through Path 2 before the microprogram emits Path 1 vertices.
  *write++ = {{0x01000101, 0x05000000, 0x03000000, 0x02000000}};
  *write++ = {{0, 0, 0, 0x50000002}};
  const u64 stateTag = GIF_TAG_AD(1);
  *write++ = GifQuad(stateTag, GIF_AD);
  *write++ = GifQuad(courtyard_xgkick::TextureState(*gs, material.texture),
                    GS_TEX0_1 + gs->PrimContext);

  *write++ = Unpack(0x3d0, 1); // Empty light list.
  *write++ = {};
  *write++ = Unpack(0x3f0, 7); // Camera matrix, scale, offset and fog bounds.
  for (unsigned axis = 1; axis <= 3; ++axis) {
    *write++ = Floats(camera.right(axis), camera.up(axis), 0, camera.forward(axis));
  }
  *write++ = Floats(-(camera.right % camera.eye), -(camera.up % camera.eye), 0,
                   -(camera.forward % camera.eye));
  *write++ = Floats(camera.focal, -camera.focal, nearClip * depthRange / 16, 1);
  *write++ = Floats(gs->OffsetX / 16.0f + gs->Width * 0.5f,
                    gs->OffsetY / 16.0f + gs->Height * 0.5f, depthBase / 16, 0);
  *write++ = Floats(0, 255, nearClip, 0);

  *write++ = Unpack(0x3fa, 3); // GIF template, color scale and surface properties.
  const u64 vertexTag = GIF_TAG(0, 1, 1, courtyard_xgkick::TriangleState(*gs),
                               GSKIT_GIF_FLG_PACKED, 3);
  *write++ = GifQuad(vertexTag, 0x512);
  *write++ = Floats(1, 1, 1, 1);
  *write++ = {};
  *write++ = Unpack(0x3ff, 1);
  *write++ = {{ProjectionEntry, OutputAddress, OutputAddress, 0}};

  unsigned sent = 0;
  const unsigned selected = eligible.count();
  unsigned chunkVertices = 0;
  Quad* header = nullptr;
  unsigned lastChunk = 0;
  const float recipWidth = 1.0f / material.mexWidth;
  const float recipHeight = 1.0f / material.mexHeight;
  for (unsigned i = 0; i < triangles; ++i) {
    if (!eligible.test(i)) continue;
    if (chunkVertices == 0) {
      *write++ = Unpack(OutputAddress, 1);
      *write++ = {};
      header = write++;
    }
    for (unsigned corner = 0; corner < 3; ++corner) {
      const auto& vertex = mesh[3 * i + corner];
      *write++ = Floats(vertex.point(1), vertex.point(2), vertex.point(3), 0);
      *write++ = Floats(vertex.s * recipWidth, vertex.t * recipHeight, 0, 0);
      *write++ = {{modulation & 0xff, (modulation >> 8) & 0xff, (modulation >> 16) & 0xff, modulation >> 24}};
      *write++ = {}; // Unlit geometry still has the normal slot in librw's layout.
    }
    chunkVertices += 3;
    ++sent;
    if (chunkVertices == VerticesPerKick || sent == selected) {
      const unsigned padded = (chunkVertices + 3) & ~3u;
      *header = Unpack(0, padded * InputSize);
      for (unsigned j = chunkVertices; j < padded; ++j) {
        for (unsigned slot = 0; slot < InputSize; ++slot) *write++ = {};
      }
      *write++ = {{0x04000000 | chunkVertices, 0x15000000, 0x13000000, 0}};
      lastChunk = chunkVertices;
      chunkVertices = 0;
    }
  }
  if (!courtyard_xgkick::SendPacket(packet, write - packet)) {
    Fail("Path 1 transfer timed out");
    return 0;
  }
  if ((courtyard_xgkick::ReadVuData(OutputAddress).words[0] & 0x7fff) != lastChunk) {
    Fail("VU1 output tag mismatch");
    return 0;
  }

  drawn = eligible;
  static unsigned projected = 0;
  if (++projected == 1 || projected == 8) {
    TraceRoom("SSPS2 LIBRW: default VU1 ramp submitted (%u triangles, draw %u)", sent, projected);
  }
  static bool tracedClipping = false;
  if (sent != triangles && !tracedClipping) {
    TraceRoom("SSPS2 LIBRW: split ramp submission, %u VU1 triangles and %u sent to EE clipping",
              sent, triangles - sent);
    tracedClipping = true;
  }
  return sent;
}

} // namespace courtyard_librw
