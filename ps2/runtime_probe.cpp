#include <Engine/Engine.h>
#include <Engine/Base/DynamicLoader.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/Stream.h>
#include <Engine/World/World.h>
#include <GameMP/Game.h>

#include "runtime_render.h"

#include <debug.h>
#include <malloc.h>
#include <sifrpc.h>
#include <sio.h>
#include <unistd.h>

#include <memory>

CGame* _pGame = nullptr;

namespace {

CTFileName ReadWorldName()
{
  const CTString path = _fnmApplicationPath + "runtime-world.txt";
  FILE* file = fopen(path, "r");
  if (!file) return CTFILENAME("Levels\\TechTest.wld");
  char filename[128];
  const int fields = fscanf(file, "%127s", filename);
  fclose(file);
  if (fields != 1 || strpbrk(filename, "/\\:") || strlen(filename) < 5
      || strcmp(filename + strlen(filename) - 4, ".wld") != 0) {
    throw "runtime-world.txt requires a world filename in Levels";
  }
  return CTFileName(CTString("Levels\\") + filename);
}

void LoadWorld(const CTFileName& worldName)
{
  char message[192];
  snprintf(message, sizeof(message), "SSPS2 RUNTIME: loading %s through CWorld",
           static_cast<const char*>(worldName));
  sio_puts(message);
  CWorld world;
  world.Load_t(worldName);
  const long entities = world.wo_cenAllEntities.Count();
  if (entities == 0) throw "the world did not load any entities";
  snprintf(message, sizeof(message), "SSPS2 RUNTIME: CWorld loaded %ld entities, EE heap %ld B",
           entities, static_cast<long>(mallinfo().uordblks));
  sio_puts(message);
  RenderLoadedWorld(world);
}

void VerifyMixer()
{
  if (_pSound->SetFormat(CSoundLibrary::SF_22050_16) != CSoundLibrary::SF_22050_16) {
    throw "engine could not open the SPU2 mixer";
  }
  {
    CSoundObject selection;
    selection.Play_t(CTFILENAME("Sounds\\Menu\\Select.wav"), SOF_NONGAME);
    if (!selection.IsPlaying()) throw "the mixer did not start the menu sample";
    for (int i = 0; i < 60; ++i) {
      _pSound->UpdateSounds();
      _pSound->MixSounds();
      usleep(10000);
    }
    if (selection.IsPlaying()) throw "the mixer did not finish the menu sample";
  }
  _pSound->SetFormat(CSoundLibrary::SF_NONE);
  sio_puts("SSPS2 RUNTIME: engine mixer played the menu sample");
}

} // namespace

int main(int argc, char** argv)
{
  sceSifInitRpc(0);
  init_scr();
  sio_init(115200, 0, 0, 0, 0);
  CTStream::EnableStreamHandling();
  sio_puts("SSPS2 RUNTIME: entering SE_InitEngine");
  try {
    SE_InitEngine(argc > 0 ? argv[0] : nullptr, "serioussam");
    sio_puts("SSPS2 RUNTIME: engine initialized");
    const std::unique_ptr<CDynamicLoader> symbols(CDynamicLoader::GetInstance(nullptr));
    if (!symbols->FindSymbol("CPlayer_DLLClass") || !symbols->FindSymbol("GAME_Create")) {
      throw "missing linked gameplay symbols";
    }
    sio_puts("SSPS2 RUNTIME: registered Player and GAME_Create");
    LoadWorld(ReadWorldName());
    VerifyMixer();
    SE_EndEngine();
    CTStream::DisableStreamHandling();
    sio_puts("SSPS2 RUNTIME: PASS, engine startup and shutdown");
    scr_printf("SSPS2 RUNTIME: PASS\n");
  } catch (const char* error) {
    sio_puts("SSPS2 RUNTIME: FAIL");
    sio_puts(error);
    scr_printf("%s\n", error);
    return 1;
  }
  sleep(2);
  return 0;
}
