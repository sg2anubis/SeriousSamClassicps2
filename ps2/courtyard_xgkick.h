#pragma once

#include <gif_registers.h>
#include <kernel.h>
#include <vif_registers.h>

namespace courtyard_xgkick {

constexpr unsigned MaxVertices = 48;
constexpr unsigned WaitPolls = 100000;
constexpr unsigned VuDataAddress = 0x1100c000;
constexpr unsigned VifPending = 0x1f | (0x1fu << 24);
constexpr unsigned GifPath1Pending = 1u << 7;
constexpr unsigned GifPathMask = 3u << 9;
constexpr unsigned GifPath1Active = 1u << 9;

struct alignas(16) Quad {
  u32 words[4];
};
static_assert(sizeof(GSPRIMSTQPOINT) == 3 * sizeof(Quad), "GS vertex packet format");

alignas(64) Quad packet[2 + 2 + 11 + MaxVertices * 3];
enum class State { Uninitialized, Ready, Failed };
State state = State::Uninitialized;
unsigned sequence = 0;
unsigned submitted = 0;
unsigned projectedByVu = 0;

#include "courtyard_xgkick_program.h"

volatile u32& DmaControl() { return *reinterpret_cast<volatile u32*>(0x10009000); }

bool WaitIdle()
{
  for (unsigned i = 0; i != WaitPolls; ++i) {
    const u32 gif = GIF_REG_STAT;
    if (!(DmaControl() & 0x100) && (VIF1_STAT & VifPending) == 0 && (gif & GifPath1Pending) == 0
        && (gif & GifPathMask) != GifPath1Active) return true;
  }
  return false;
}

bool Disable(const char* reason)
{
  state = State::Failed;
  TraceRoom("SSPS2 XGKICK: falling back to EE (%s, VIF1=%08x GIF=%08x)",
            reason, VIF1_STAT, GIF_REG_STAT);
  return false;
}

bool SendPacket(Quad* data, unsigned quads, bool chain = false)
{
#ifdef SSPS2_GPU_GUARD
  GuardStage("vif-send",2,quads);
  if (!WaitIdle()) GuardStop("PRE_VIF1");
#endif
  const unsigned addressRegister = chain ? 0x10009030 : 0x10009010;
  auto& address = *reinterpret_cast<volatile u32*>(addressRegister);
  auto& count = *reinterpret_cast<volatile u32*>(0x10009020);
  SyncDCache(data, data + quads);
  address = reinterpret_cast<u32>(data);
  count = chain ? 0 : quads;
  DmaControl() = chain ? 0x105 : 0x101; // TTE off in both modes.
  asm volatile("sync" ::: "memory");
  for (unsigned i = 0; i != WaitPolls; ++i) {
    if ((DmaControl() & 0x100) == 0) {
#ifdef SSPS2_GPU_GUARD
      GuardStage("xgkick-wait",512,quads);
      if (!WaitIdle()) GuardStop("VIF1_PATH1");
      GuardStage("vif-idle",4,quads);
      return true;
#else
      return WaitIdle();
#endif
    }
  }
#ifdef SSPS2_GPU_GUARD
  GuardStop("VIF1_DMA");
#else
  return false;
#endif
}

bool Send(unsigned quads) { return SendPacket(packet, quads); }

bool Initialize()
{
  constexpr unsigned programQuads = sizeof(courtyard_xgkick_bin) / sizeof(Quad);
  static_assert(sizeof(courtyard_xgkick_bin) % sizeof(Quad) == 0, "MPG payload alignment");
  if (!WaitIdle()) return Disable("VIF1 busy at startup");
  dmaKit_chan_init(DMA_CHANNEL_VIF1);
  VIF1_FBRST = VIF_SET_FBRST(1, 0, 0, 0);
  packet[0] = {{0, 0, 0, (0x4au << 24) | (programQuads * 2 << 16)}};
  std::memcpy(packet + 1, courtyard_xgkick_bin, sizeof(courtyard_xgkick_bin));
  if (!Send(1 + programQuads)) return Disable("microprogram upload timed out");
  state = State::Ready;
  return true;
}

Quad GifQuad(u64 payload, u64 registers)
{
  return {{static_cast<u32>(payload), static_cast<u32>(payload >> 32),
           static_cast<u32>(registers), static_cast<u32>(registers >> 32)}};
}

unsigned TextureExponent(unsigned size)
{
  return 32 - __builtin_clz(size == 1 ? 1u : size - 1u) - (size == 1);
}

u64 TextureState(const GSGLOBAL& gs, const GSTEXTURE& tex)
{
  const auto tw = TextureExponent(tex.Width);
  const auto th = TextureExponent(tex.Height);
  if (!tex.VramClut) {
    return GS_SETREG_TEX0(tex.Vram / 256, tex.TBW, tex.PSM, tw, th,
                        gs.PrimAlphaEnable, 0, 0, 0, 0, 0, GS_CLUT_STOREMODE_NOLOAD);
  }
  return GS_SETREG_TEX0(tex.Vram / 256, tex.TBW, tex.PSM, tw, th, gs.PrimAlphaEnable, 0,
                      tex.VramClut / 256, tex.ClutPSM, tex.ClutStorageMode, 0, GS_CLUT_STOREMODE_LOAD);
}

u64 TriangleState(const GSGLOBAL& gs)
{
  return GS_SETREG_PRIM(GS_PRIM_PRIM_TRIANGLE, 1, 1, gs.PrimFogEnable,
                       gs.PrimAlphaEnable, gs.PrimAAEnable, 0, gs.PrimContext, 0);
}

Quad ReadVuData(unsigned offset)
{
  const auto* addr = reinterpret_cast<const void*>(VuDataAddress + offset * sizeof(Quad));
  Quad value;
  asm volatile("lq $8, 0(%1)\n\tsq $8, %0" : "=m"(value) : "r"(addr) : "$8", "memory");
  return value;
}

Quad Completion() { return ReadVuData(1); }

bool Ready()
{
  return state == State::Ready || (state == State::Uninitialized && Initialize());
}

void FinishPath3(GSGLOBAL* gs, const GSTEXTURE& tex)
{
  // Submit the queued draw and any inline texture and palette uploads before Path 1.
#ifdef SSPS2_GPU_GUARD
  GuardStage("path3-drain",1);
#endif
  gsKit_set_texfilter(gs, tex.Filter);
  gsKit_queue_exec(gs);
  gsKit_finish();
}

u32 FloatWord(float value)
{
  u32 word;
  std::memcpy(&word, &value, sizeof(word));
  return word;
}

Quad FloatQuad(float x, float y, float z)
{
  return {{FloatWord(x), FloatWord(y), FloatWord(z), 0}};
}

enum class Projection { Drawn, Clipped, Unavailable };

Projection DrawMesh(GSGLOBAL* gs, const RoomTexture& material, const std::vector<RoomVertex>& mesh,
                    const CameraTransform& camera,
                    float nearClip, float depthBase, float depthRange, u32 modulation)
{
  const unsigned vertices = mesh.size();
  if (!vertices || vertices > MaxVertices || state == State::Failed) {
    return Projection::Unavailable;
  }
  // CLIP compares against |w|. Reject vertices behind the near plane before VU1 projects.
  for (const auto& vertex : mesh) {
    if ((camera.forward % (vertex.point - camera.eye)) <= nearClip) return Projection::Clipped;
  }
  if (!Ready()) return Projection::Unavailable;
  FinishPath3(gs, material.texture);

  const auto& tex = material.texture;
  sequence = sequence % 65535 + 1;
  const unsigned dataQuads = 11 + vertices * 2;
  packet[0] = {{0x01000101, 0x05000000, 0, 0x6c000000u | (dataQuads << 16)}};
  packet[1] = {{sequence, vertices, static_cast<u32>(gs->OffsetX), static_cast<u32>(gs->OffsetY)}};
  packet[2] = {};
  for (unsigned axis = 1; axis <= 3; ++axis) {
    packet[axis + 2] = FloatQuad(camera.right(axis), camera.up(axis), camera.forward(axis));
  }
  packet[6] = FloatQuad(camera.eye(1), camera.eye(2), camera.eye(3));
  packet[7] = FloatQuad(gs->Width * 0.5f, gs->Height * 0.5f, depthBase);
  packet[8] = FloatQuad(camera.focal, -camera.focal, nearClip);
  packet[9] = FloatQuad(camera.focal / (gs->Width * 0.5f),
                        camera.focal / (gs->Height * 0.5f), nearClip);
  packet[10] = FloatQuad(1.0f / material.mexWidth, 1.0f / material.mexHeight, depthRange);
  packet[11] = {{modulation & 0xff, (modulation >> 8) & 0xff, (modulation >> 16) & 0xff, modulation >> 24}};
  for (unsigned i = 0; i < vertices; ++i) {
    const auto& vertex = mesh[i];
    packet[12 + 2 * i] = FloatQuad(vertex.point(1), vertex.point(2), vertex.point(3));
    packet[13 + 2 * i] = FloatQuad(vertex.s, vertex.t, 0.0f);
  }
  auto* gif = packet + 1 + dataQuads;
  // A second UNPACK writes the material state and a PACKED STQ/RGBA/XYZ2 tag.
  gif[0] = {{0, 0, 0, 0x6c040060}};
  const u64 stateTag = GIF_TAG(2,0,0,0,GSKIT_GIF_FLG_PACKED,1);
  const u64 vertexTag = GIF_TAG(vertices,1,0,0,GSKIT_GIF_FLG_PACKED,3);
  gif[1] = GifQuad(stateTag, GIF_AD);
  gif[2] = GifQuad(TextureState(*gs, tex), GS_TEX0_1 + gs->PrimContext);
  gif[3] = GifQuad(TriangleState(*gs), GS_PRIM);
  gif[4] = GifQuad(vertexTag, 2u | (1u << 4) | (5u << 8));
  gif[5] = {{0x14000008, 0x13000000, 0, 0}};
  if (!Send(7 + dataQuads)) {
    Disable("projected Path 1 transfer timed out");
    return Projection::Unavailable;
  }
  const auto result = Completion();
  if (result.words[0] != sequence) {
    Disable("projected Path 1 completion token mismatch");
    return Projection::Unavailable;
  }
  if (!result.words[1]) return Projection::Clipped;
  if (++projectedByVu == 8) {
    TraceRoom("SSPS2 XGKICK: verified 8 VU1-projected ramp packets (%u vertices)", vertices);
  }
  return Projection::Drawn;
}

bool Draw(GSGLOBAL* gs, const GSTEXTURE& tex, unsigned vertices, const GSPRIMSTQPOINT* projected)
{
  if (state == State::Failed || vertices == 0 || vertices > MaxVertices) return false;
  if (state == State::Uninitialized && !Initialize()) return false;

  FinishPath3(gs, tex);

  sequence = sequence % 65535 + 1;
  const unsigned gifPayload = 2 + vertices * 3;
  const unsigned unpackQuads = 2 + 1 + gifPayload;
  packet[0] = {{0x01000101, 0x05000000, 0, 0x6c000000u | (unpackQuads << 16)}};
  packet[1] = {{sequence, 0, 0, 0}};
  packet[2] = {};
  const u64 tag = GIF_TAG_AD(gifPayload);
  packet[3] = GifQuad(tag, GIF_AD);
  packet[4] = GifQuad(TextureState(*gs, tex), GS_TEX0_1 + gs->PrimContext);
  packet[5] = GifQuad(TriangleState(*gs), GS_PRIM);
  std::memcpy(packet + 6, projected, vertices * sizeof(*projected));
  // MSCAL launches Path 1. FLUSHA fences the GIF before the packet is reused.
  packet[1 + unpackQuads] = {{0x14000000, 0x13000000, 0, 0}};
  if (!Send(2 + unpackQuads) || Completion().words[0] != sequence) {
    return Disable("Path 1 completion failed");
  }
  if (++submitted == 8) {
    TraceRoom("SSPS2 XGKICK: verified 8 ramp floor packets (%u projected vertices)", vertices);
  }
  return true;
}

} // namespace courtyard_xgkick
