#include <Engine/Engine.h>
#include <Engine/Base/DynamicLoader.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Timer.h>
#include <Engine/Network/Network.h>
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

using CreateGame = CGame* (*)();

bool UseLocalSession()
{
  const CTString path = _fnmApplicationPath + "runtime-session.txt";
  FILE* file = fopen(path, "r");
  if (!file) return false;
  char mode[24];
  const int fields = fscanf(file, "%23s", mode);
  fclose(file);
  if (fields != 1 || strcmp(mode, "single-player") != 0) {
    throw "runtime-session.txt requires single-player";
  }
  return true;
}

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

void FinishGame(CGame* game)
{
  game->End();
  delete game;
  _pGame = nullptr;
}

void RunLocalSession(CreateGame create, const CTFileName& world)
{
  std::unique_ptr<CGame> pending(create());
  if (!pending) throw "the game factory returned no game";
  _pGame = pending.get();
  try {
    pending->Initialize(CTFILENAME("Data\\SeriousSam.gms"));
  } catch (...) {
    _pGame = nullptr;
    throw;
  }
  std::unique_ptr<CGame, decltype(&FinishGame)> game(pending.release(), FinishGame);

  game->gm_strNetworkProvider = "Local";
  game->gm_aiStartLocalPlayers[0] = game->gm_iSinglePlayer;
  for (int slot = 1; slot < 4; ++slot) game->gm_aiStartLocalPlayers[slot] = -1;
  game->gm_StartSplitScreenCfg = CGame::SSC_PLAY1;
  CSessionProperties properties;
  game->SetSinglePlayerSession(properties);
  sio_puts("SSPS2 SESSION: starting a local single-player game");
  if (!game->NewGame(world, world, properties)) throw "could not start the local game";

  const TIME start = _pNetwork->GetGameTime();
  TIME elapsed = 0;
  for (int frame = 0; frame < 300 && elapsed < 3.0f; ++frame) {
    _pTimer->HandleTimerHandlers();
    game->GameMainLoop();
    elapsed = _pNetwork->GetGameTime() - start;
    usleep(15000);
  }
  const long players = game->GetPlayersCount();
  const long live = game->GetLivePlayersCount();
  char message[160];
  snprintf(message, sizeof(message),
           "SSPS2 SESSION: %ld players, %ld live, %.2f simulation seconds, EE heap %ld B",
           players, live, static_cast<double>(elapsed), static_cast<long>(mallinfo().uordblks));
  sio_puts(message);
  if (elapsed < 3.0f || players != 1 || live != 1) {
    throw "the local game did not advance three seconds with a live player";
  }
  RenderLoadedWorld(_pNetwork->ga_World);
  game.reset();
  sio_puts("SSPS2 SESSION: PASS");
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
    auto create = reinterpret_cast<CreateGame>(symbols->FindSymbol("GAME_Create"));
    if (!symbols->FindSymbol("CPlayer_DLLClass") || !create) {
      throw "missing linked gameplay symbols";
    }
    sio_puts("SSPS2 RUNTIME: registered Player and GAME_Create");
    const CTFileName world = ReadWorldName();
    if (UseLocalSession()) {
      RunLocalSession(create, world);
    } else {
      LoadWorld(world);
    }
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
