#include <stdio.h>
#include <string.h>
#include <rw.h>

#include "courtyard-replay.h"
#include "courtyard-hud.h"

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

struct LibrwHudRect {
  // Flush in small triangle-list chunks to fit the immediate-mode VU buffers.
  ps2::Im2DVertex vertices[48];
  unsigned used;

  LibrwHudRect() : used(0) {}

  void Flush()
  {
    if (used) im2d::RenderPrimitive(PRIMTYPETRILIST, vertices, used);
    used = 0;
  }

  void operator()(int x0, int y0, int x1, int y1, bool lit)
  {
    const int x[] = {x0, x1, x0, x1, x1, x0};
    const int y[] = {y0, y0, y1, y0, y1, y1};
    const unsigned shade = lit ? 248 : 16;
    for (unsigned i = 0; i < 6; ++i) {
      ps2::Im2DVertex& v = vertices[used++];
      v.setScreenX(x[i]);
      v.setScreenY(y[i]);
      v.setScreenZ(im2d::GetNearZ());
      v.setCameraZ(1.0f);
      v.setRecipCameraZ(1.0f);
      v.setU(0.0f, 1.0f);
      v.setV(0.0f, 1.0f);
      v.PAD = 0.0f;
      v.setColor(shade, shade, shade, 255);
    }
    if (used == sizeof(vertices) / sizeof(vertices[0])) Flush();
  }
};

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
  ReplayHud hud;
  LibrwHudRect hudRect;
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
    const unsigned submit = ReplayTicks() - frameStart;
    SetRenderStatePtr(TEXTURERASTER, nil);
    SetRenderState(ZTESTENABLE, 0);
    ps2::setTexture(nil, 0, 0, 0);
    ps2::flushGSRegs();
    hud.Draw("LIBRW", hudRect);
    hudRect.Flush();
    camera->endUpdate();
    float drawTime, syncTime;
    ps2::endFrame(&drawTime, &syncTime);
    const unsigned elapsed = ReplayTicks() - frameStart;
    if (frame >= WarmupFrames) hud.Sample(elapsed);
    if (frame >= WarmupFrames && frame < WarmupFrames + ReplayFrames) {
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
      char text[64];
      hud.Format(text, "LIBRW");
      printf("COURTYARD LIBRW: steady, %s\n", text);
    }
  }
}
