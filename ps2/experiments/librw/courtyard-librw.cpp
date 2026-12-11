#include <stdio.h>
#include <string.h>
#include <rw.h>

#include "courtyard-replay.h"

using namespace rw;

void StartTime();

static Texture* CreateTexture(const ReplayTexture& source)
{
  Image* image = Image::create(source.width, source.height, 32);
  image->allocate();
  for (unsigned y = 0; y < source.height; ++y) {
    memcpy(image->pixels + y * image->stride, source.pixels + y * source.width,
           source.width * sizeof(source.pixels[0]));
  }
  Raster* raster = Raster::createFromImage(image);
  image->destroy();
  if (!raster) return 0;
  Texture* texture = Texture::create(raster);
  texture->setFilter(Texture::LINEAR);
  texture->setAddressU(Texture::WRAP);
  texture->setAddressV(Texture::WRAP);
  return texture;
}

static Atomic* CreateBrush(const ReplayBatch& batch, Texture* texture, World* world)
{
  Material* material = Material::create();
  material->setTexture(texture);
  Geometry* geometry = Geometry::create(batch.vertexCount, batch.vertexCount / 3,
      Geometry::POSITIONS | Geometry::PRELIT | Geometry::TEXTURED);
  geometry->matList.appendMaterial(material);
  material->destroy();
  for (unsigned i = 0; i < batch.vertexCount; ++i) {
    const ReplayVertex& vertex = batch.vertices[i];
    V3d& position = geometry->morphTargets[0].vertices[i];
    // librw projects a camera that looks down +Z with its X axis to screen left.
    position.x = -vertex.x;
    position.y = vertex.y;
    position.z = vertex.z;
    geometry->texCoords[0][i].u = vertex.u;
    geometry->texCoords[0][i].v = vertex.v;
    const RGBA white = {255, 255, 255, 255};
    geometry->colors[i] = white;
  }
  for (unsigned i = 0; i < batch.vertexCount / 3; ++i) {
    Triangle& triangle = geometry->triangles[i];
    triangle.v[0] = 3 * i;
    triangle.v[1] = 3 * i + 1;
    triangle.v[2] = 3 * i + 2;
    triangle.matId = 0;
  }
  geometry->calculateBoundingSphere();
  geometry->unlock();
  Atomic* brush = Atomic::create();
  brush->setFrame(Frame::create());
  brush->setGeometry(geometry, 0);
  geometry->destroy();
  world->addAtomic(brush);
  return brush;
}

int main()
{
  printf("COURTYARD LIBRW: boot\n");
  if (!Engine::init()) return 1;
  ps2::registerPDSPlugin(40);
  ps2::registerPluginPDSPipes();
  registerMeshPlugin();
  registerNativeDataPlugin();
  ps2::registerADCPlugin();
  EngineOpenParams params;
  memset(&params, 0, sizeof(params));
  ps2::adcHack = true;
  if (!Engine::open(&params) || !Engine::start()) return 2;

  World* world = World::create();
  VideoMode mode;
  Engine::getVideoModeInfo(&mode, Engine::getCurrentVideoMode());
  Camera* camera = Camera::create();
  camera->setFrame(Frame::create());
  camera->frameBuffer = Raster::create(mode.width, mode.height, 0, Raster::CAMERA);
  camera->zBuffer = Raster::create(mode.width, mode.height, 0, Raster::ZBUFFER);
  camera->setNearPlane(0.12f);
  camera->setFarPlane(4096.0f);
  const V2d view = {viewX, viewY};
  camera->setViewWindow(&view);
  world->addCamera(camera);

  Texture* textures[sizeof(replayTextures) / sizeof(replayTextures[0])];
  Atomic* batches[sizeof(replayBatches) / sizeof(replayBatches[0])];
  unsigned i;
  for (i = 0; i < sizeof(textures) / sizeof(textures[0]); ++i) {
    textures[i] = CreateTexture(replayTextures[i]);
    if (!textures[i]) return 3;
  }
  for (i = 0; i < sizeof(batches) / sizeof(batches[0]); ++i) {
    batches[i] = CreateBrush(replayBatches[i], textures[replayBatches[i].material], world);
  }

  RGBA background = {37, 45, 57, 255};
  unsigned long long frameTicks = 0, submitTicks = 0;
  unsigned peakFrame = 0, peakSubmit = 0;
  unsigned frame;
  for (frame = 0;; ++frame) {
    const unsigned frameStart = ReplayTicks();
    const ReplayCamera pose = CameraAt(frame);
    Matrix matrix;
    matrix.setIdentity();
    matrix.right.x = pose.cosine;
    matrix.right.z = pose.sine;
    matrix.at.x = -pose.sine;
    matrix.at.z = pose.cosine;
    matrix.pos.x = -pose.x;
    matrix.pos.z = pose.z;
    camera->getFrame()->transform(&matrix, COMBINEREPLACE);
    StartTime();
    ps2::beginFrame(frame);
    camera->clear(&background, Camera::CLEARIMAGE | Camera::CLEARZ);
    camera->beginUpdate();
    SetRenderState(CULLMODE, CULLNONE);
    SetRenderState(ZTESTENABLE, 1);
    for (i = 0; i < sizeof(batches) / sizeof(batches[0]); ++i) {
      if (replayBatches[i].sky) {
        V3d offset = {-pose.x, 0, pose.z};
        batches[i]->getFrame()->translate(&offset, COMBINEREPLACE);
      }
      batches[i]->render();
    }
    camera->endUpdate();
    const unsigned submit = ReplayTicks() - frameStart;
    float drawTime, syncTime;
    ps2::endFrame(&drawTime, &syncTime);
    if (frame >= WarmupFrames && frame < WarmupFrames + ReplayFrames) {
      const unsigned elapsed = ReplayTicks() - frameStart;
      frameTicks += elapsed;
      if (elapsed > peakFrame) peakFrame = elapsed;
      submitTicks += submit;
      if (submit > peakSubmit) peakSubmit = submit;
    }
    if (frame + 1 == WarmupFrames + ReplayFrames) {
      printf("COURTYARD LIBRW: frames=%u frame_avg=%u frame_peak=%u submit_avg=%u submit_peak=%u\n",
             ReplayFrames, static_cast<unsigned>(frameTicks / ReplayFrames), peakFrame,
             static_cast<unsigned>(submitTicks / ReplayFrames), peakSubmit);
    }
    if (frame == WarmupFrames + ReplayFrames + 30) {
      printf("COURTYARD LIBRW: steady\n");
    }
  }
}
