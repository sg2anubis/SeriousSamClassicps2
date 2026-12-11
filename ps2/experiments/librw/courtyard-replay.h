#pragma once

#include <math.h>

struct ReplayTexture {
  unsigned width, height, masked;
  const unsigned* pixels;
};

struct ReplayVertex {
  float x, y, z, u, v;
};

struct ReplayBatch {
  unsigned material, vertexCount, sky, ramp;
  const ReplayVertex* vertices;
};

struct ReplayCamera {
  float x, z, sine, cosine;
};

static const unsigned ReplayFrames = 360;
static const unsigned WarmupFrames = 60;

inline ReplayCamera CameraAt(unsigned frame)
{
  // Both builds make the same six-second loop at 60 displayed frames per second.
  const unsigned benchmarkEnd = WarmupFrames + ReplayFrames;
  const unsigned holdFrames = 90;
  const unsigned motionFrame = frame < WarmupFrames ? 0 :
      frame < benchmarkEnd ? frame - WarmupFrames :
      frame < benchmarkEnd + holdFrames ? 0 : frame - benchmarkEnd - holdFrames;
  const float phase = (motionFrame % ReplayFrames) * (6.28318530718f / ReplayFrames);
  const float yaw = 0.17f * sinf(phase);
  ReplayCamera camera = {1.6f * sinf(phase), 9.0f * (1.0f - cosf(phase)), sinf(yaw), cosf(yaw)};
  return camera;
}

inline unsigned ReplayTicks()
{
  unsigned count;
  __asm__ volatile("mfc0 %0, $9" : "=r"(count));
  return count;
}

#include "courtyard-data.inc"
