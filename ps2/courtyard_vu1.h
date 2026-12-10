#pragma once

#include <vif_registers.h>
#include <kernel.h>

namespace courtyard_vu1 {

constexpr unsigned MaxVertices = 48;
constexpr unsigned Input = 8;
constexpr unsigned Output = 96;
constexpr unsigned Done = 6;
// EE address of VU1 data RAM. The adjacent 0x11008000 range is microcode RAM.
constexpr u32 DataAddress = 0x1100c000;
constexpr unsigned WaitPolls = 100000;
constexpr u32 VifBusy = 0x1f | (0x1fu << 24);

struct alignas(16) Quad {
  u32 words[4];
};

alignas(64) Quad packet[Input + MaxVertices + 2];
enum class State { Uninitialized, Ready, Failed };
State state = State::Uninitialized;
unsigned sequence = 0;
unsigned verifiedBatches = 0;

#include "courtyard_vu1_program.h"

u32 FloatWord(float value)
{
  u32 word;
  std::memcpy(&word, &value, sizeof(word));
  return word;
}

float WordFloat(u32 word)
{
  float value;
  std::memcpy(&value, &word, sizeof(value));
  return value;
}

Quad ReadVU(unsigned address)
{
  const auto* memory = reinterpret_cast<const void*>(DataAddress + address * sizeof(Quad));
  Quad value;
  asm volatile("lq $8, 0(%1)\n\tsq $8, %0" : "=m"(value) : "r"(memory) : "$8", "memory");
  return value;
}

bool WaitIdle()
{
  for (unsigned i = 0; i != WaitPolls; ++i) {
    if ((VIF1_STAT & VifBusy) == 0) return true;
  }
  return false;
}

bool Disable(const char* reason)
{
  state = State::Failed;
  TraceRoom("SSPS2 VU1: falling back to EE (%s, VIF1=%08x)", reason, VIF1_STAT);
  VIF1_FBRST = VIF_SET_FBRST(1, 0, 0, 0);
  return false;
}

bool Send(unsigned quads)
{
  auto& D1_CHCR = *reinterpret_cast<volatile u32*>(0x10009000);
  auto& D1_MADR = *reinterpret_cast<volatile u32*>(0x10009010);
  auto& D1_QWC = *reinterpret_cast<volatile u32*>(0x10009020);
  SyncDCache(packet, packet + quads);
  D1_MADR = reinterpret_cast<u32>(packet);
  D1_QWC = quads;
  D1_CHCR = 0x101; // Normal transfer from EE memory, with no tag transfer.
  asm volatile("sync" ::: "memory");
  for (unsigned i = 0; i != WaitPolls; ++i) {
    if ((D1_CHCR & 0x100) == 0) return WaitIdle();
  }
  return false;
}

bool Initialize()
{
  constexpr unsigned ProgramQuads = sizeof(courtyard_vu1_bin) / sizeof(Quad);
  static_assert(sizeof(courtyard_vu1_bin) % sizeof(Quad) == 0, "MPG payload alignment");
  if (!WaitIdle()) return Disable("VIF1 busy at startup");
  dmaKit_chan_init(DMA_CHANNEL_VIF1);
  VIF1_FBRST = VIF_SET_FBRST(1, 0, 0, 0);
  packet[0] = {{0, 0, 0, (0x4au << 24) | (ProgramQuads * 2 << 16)}};
  std::memcpy(packet + 1, courtyard_vu1_bin, sizeof(courtyard_vu1_bin));
  if (!Send(1 + ProgramQuads)) {
    return Disable("microprogram upload timed out");
  }
  state = State::Ready;
  return true;
}

bool Transform(const DrawSurface& surface, const CameraTransform& camera, FLOAT3D* result)
{
  const unsigned count = surface.mesh.size();
  if (count == 0 || count > MaxVertices || state == State::Failed) return false;
  if (state == State::Uninitialized && !Initialize()) return false;

  // STCYCL(1,1), STMOD(0), NOP, UNPACK(V4-32) at VU data address zero.
  packet[0] = {{0x01000101, 0x05000000, 0, 0x6c000000u | ((Input + count) << 16)}};
  for (unsigned axis = 1; axis <= 3; ++axis) {
    packet[axis] = {{FloatWord(camera.right(axis)), FloatWord(camera.up(axis)),
                     FloatWord(camera.forward(axis)), 0}};
  }
  sequence = sequence % 65535 + 1;
  packet[4] = {{count, sequence, 0, 0}};
  packet[5] = {{FloatWord(camera.eye(1)), FloatWord(camera.eye(2)), FloatWord(camera.eye(3)), 0}};
  for (unsigned i = 6; i <= Input; ++i) packet[i] = {};
  for (unsigned i = 0; i < count; ++i) {
    const auto& point = surface.mesh[i].point;
    packet[1 + Input + i] = {{FloatWord(point(1)), FloatWord(point(2)), FloatWord(point(3)), 0}};
  }
  // MSCAL(0), FLUSHE and two NOPs. The VU writes a per-launch completion token.
  packet[1 + Input + count] = {{0x14000000, 0x10000000, 0, 0}};
  const bool sent = Send(2 + Input + count);
  unsigned token = 0;
  if (sent) {
    for (unsigned i = 0; i < WaitPolls; ++i) {
      token = ReadVU(Done).words[0];
      if (token == sequence) break;
    }
  }
  if (!sent || token != sequence) {
    const auto control = ReadVU(3);
    const auto v = ReadVU(Output);
    TraceRoom("SSPS2 VU1: completion DMA=%d token=%08x expect=%u control=%08x,%08x output=%08x,%08x,%08x",
              sent, token, sequence, control.words[0], control.words[1], v.words[0], v.words[1], v.words[2]);
    return Disable("transform completion failed");
  }

  float maxError = 0.0f;
  const bool verify = verifiedBatches < 8;
  for (unsigned i = 0; i < count; ++i) {
    const auto value = ReadVU(Output + i);
    result[i] = {WordFloat(value.words[0]), WordFloat(value.words[1]), WordFloat(value.words[2])};
    if (verify) {
      const auto reference = camera.ToCamera(surface.mesh[i].point - camera.eye);
      for (unsigned axis = 1; axis <= 3; ++axis) {
        const float error = std::fabs(result[i](axis) - reference(axis));
        if (!(error <= 0.0005f)) {
          TraceRoom("SSPS2 VU1: vertex %u axis %u VU %.6f EE %.6f",
                    i, axis, result[i](axis), reference(axis));
          return Disable("transform verification");
        }
        maxError = std::max(maxError, error);
      }
    }
  }
  if (verify && ++verifiedBatches == 8) {
    TraceRoom("SSPS2 VU1: verified 8 ramp floor batches (%u vertices, last delta %.7f)", count, maxError);
  }
  return true;
}

} // namespace courtyard_vu1
