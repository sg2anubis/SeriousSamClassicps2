#include <stdio.h>
#include <string.h>
#include <rw.h>

#include "ramp-capture.inc"

using namespace rw;

void StartTime();

static Atomic* CreateRamp(World* world)
{
  const int vertexCount = sizeof(rampVertices) / sizeof(rampVertices[0]);
  Image* image = Image::create(rampWidth, rampHeight, 32);
  image->allocate();
  for (int row = 0; row < rampHeight; ++row) {
    memcpy(image->pixels + row * image->stride, rampPixels + row * rampWidth,
           rampWidth * sizeof(rampPixels[0]));
  }
  Raster* raster = Raster::createFromImage(image);
  image->destroy();
  if (!raster) return 0;

  Texture* texture = Texture::create(raster);
  texture->setFilter(Texture::LINEAR);
  texture->setAddressU(Texture::WRAP);
  texture->setAddressV(Texture::WRAP);
  Material* material = Material::create();
  material->setTexture(texture);
  texture->destroy();

  Geometry* geometry = Geometry::create(vertexCount, vertexCount / 3,
      Geometry::POSITIONS | Geometry::PRELIT | Geometry::TEXTURED);
  geometry->matList.appendMaterial(material);
  material->destroy();
  for (int i = 0; i < vertexCount; ++i) {
    V3d* positions = geometry->morphTargets[0].vertices;
    positions[i].x = rampVertices[i][0];
    positions[i].y = rampVertices[i][1];
    positions[i].z = rampVertices[i][2];
    geometry->texCoords[0][i].u = rampVertices[i][3];
    geometry->texCoords[0][i].v = rampVertices[i][4];
    const RGBA white = {255, 255, 255, 255};
    geometry->colors[i] = white;
  }
  for (int i = 0; i < vertexCount / 3; ++i) {
    Triangle& triangle = geometry->triangles[i];
    triangle.v[0] = 3 * i;
    triangle.v[1] = 3 * i + 1;
    triangle.v[2] = 3 * i + 2;
    triangle.matId = 0;
  }
  geometry->calculateBoundingSphere();
  geometry->unlock();

  Atomic* ramp = Atomic::create();
  ramp->setFrame(Frame::create());
  ramp->setGeometry(geometry, 0);
  geometry->destroy();
  world->addAtomic(ramp);
  return ramp;
}

int main()
{
  printf("LIBRW RAMP: boot\n");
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
  printf("LIBRW RAMP: backend started\n");

  BBox bounds = {{-512.0f, -512.0f, -512.0f}, {512.0f, 512.0f, 512.0f}};
  World* world = World::create(&bounds);
  VideoMode mode;
  Engine::getVideoModeInfo(&mode, Engine::getCurrentVideoMode());
  Camera* camera = Camera::create();
  camera->setFrame(Frame::create());
  camera->frameBuffer = Raster::create(mode.width, mode.height, 0, Raster::CAMERA);
  camera->zBuffer = Raster::create(mode.width, mode.height, 0, Raster::ZBUFFER);
  camera->setNearPlane(0.12f);
  camera->setFarPlane(512.0f);
  const V2d view = {rampView[0], rampView[1]};
  camera->setViewWindow(&view);
  world->addCamera(camera);

  Atomic* ramp = CreateRamp(world);
  if (!ramp) return 3;
  RGBA background = {37, 45, 57, 255};
  unsigned frame = 0;
  for (;;) {
    StartTime();
    ps2::beginFrame(frame);
    camera->clear(&background, Camera::CLEARIMAGE | Camera::CLEARZ);
    camera->beginUpdate();
    SetRenderState(CULLMODE, CULLNONE);
    ramp->render();
    camera->endUpdate();
    float drawTime, syncTime;
    ps2::endFrame(&drawTime, &syncTime);
    if (++frame == 600) printf("LIBRW RAMP: 600 frames submitted\n");
  }
}
