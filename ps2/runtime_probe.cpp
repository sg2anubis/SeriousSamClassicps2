#include "ps2_build_id.h"
#include "spu_effects.h"
#include "music_stream.h"
#include "DataPath.h"
#include <sys/stat.h>
#include <Engine/Engine.h>
#include <Engine/Base/DynamicLoader.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/Input.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Timer.h>
#include <Engine/Network/Network.h>
#include <Engine/Sound/SoundDecoder.h>
#include <Engine/World/World.h>
#include <GameMP/Game.h>

#include "runtime_render.h"
#include "room_render.h"
#include "pad_input.h"
#include "usb_trace.h"

#include <debug.h>
#include <kernel.h>
#include <malloc.h>
#include <libmc.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>
#include <sio.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

CGame* _pGame = nullptr;
unsigned PS2DiscardedRpcCompletions();

namespace {

using CreateGame = CGame* (*)();

enum class SessionMode { None, SinglePlayer, ControllerCheck, Play, Resume };

#ifdef PS2_PLAY_DEFAULT
constexpr bool PlayByDefault = true;
#else
constexpr bool PlayByDefault = false;
#endif

RoomVideoMode ReadStartupVideoMode(bool discBoot)
{
  scr_printf("Serious Sam PS2 001.91A\n"
             "L1: half-res interlaced    R1: 480p (compatible input)\n"
             "X or no button: standard interlaced\n");
  if (discBoot) scr_printf("Square: ASYNC USB    Triangle + Square: SYNC USB\n"
#ifdef SSPS2_RAMP_LIBRW
                           "Down + Square: VU1 rooms (default EE)\n"
#endif
                           "Circle + Square: LINEAR (default SWIZZLED)\nAudio: SPU2 effects (R2 + Square: PCM comparison)\nSelect + Square: Vorbis (default IMA stereo)\nHold L2 with selection for original pacing\n");
  TraceRoom("SSPS2 VIDEO: waiting for startup selection");
  RoomVideoMode video = RoomVideoMode::Standard;
  for (int i = 0; i < 100; ++i) {
    const auto pad = PS2ReadPad(0);
#ifdef SSPS2_RAMP_LIBRW
    ps2RoomVu1 = pad.Pressed(PS2Down);
#endif
    ps2Swizzle = !pad.Pressed(PS2Circle);
    ps2CombatPacing = !pad.Pressed(PS2L2);
    ps2StreamMusic = !pad.Pressed(PS2Select);
    ps2RequestSpu = !pad.Pressed(PS2R2);
    if (pad.Pressed(PS2L1)) video = RoomVideoMode::HalfResolution;
    else if (pad.Pressed(PS2R1)) video = RoomVideoMode::Progressive480;
    if (discBoot && pad.Pressed(PS2Square)) {
      const bool requestAsync = !pad.Pressed(PS2Triangle);
      const char* mode = requestAsync ? "ASYNC" : "SYNC";
      scr_printf("\n  %s selected. Release buttons now.\n  Checking USB...\n", mode);
      scr_printf("  Combat pacing: %s\n", ps2CombatPacing ? "2 ticks" : "original");
      scr_printf("  Audio: %s\n", ps2RequestSpu ? "SPU2 ADPCM + music" : "PCM + music");
      scr_printf("  Music: %s\n", ps2StreamMusic ? "IMA stereo" : "Vorbis");
      TraceRoom("SSPS2 MUSIC REQUEST: %s", ps2StreamMusic ? "IMA" : "VORBIS");
      scr_printf("  Upload: %s\n", ps2Swizzle ? "SWIZZLED" : "LINEAR");
      scr_printf("  Room renderer: [ %s ]\n", ps2RoomVu1 ? "VU1" : "EE");
      EnableRoomDiagnostics(false);
      TraceRoom("SSPS2 ROOM MODE: %s", ps2RoomVu1 ? "VU1" : "EE");
      TraceRoom("SSPS2 DIAGNOSTICS: mode=unified pacing=%s", ps2CombatPacing ? "limited" : "original");
      TraceRoom("SSPS2 SOUND REQUEST: %s", ps2RequestSpu ? "SPU2" : "PCM");
      TraceRoom("SSPS2 UPLOAD MODE: %s", ps2Swizzle ? "SWIZZLED" : "LINEAR");
      const auto destination = StartUsbTrace();
      if (destination == TraceDestination::WriteFailed) {
        scr_setfontcolor(0x004080ff);
        scr_printf("\n  [ LOG SAVE FAILED ]  %s\n  Check USB drive and memory card.\n", mode);
      } else {
        const bool usb = destination == TraceDestination::Usb;
        if (!usb) mode = "CARD";
        else if (requestAsync && !EnableAsyncTrace()) {
          mode = "SYNC";
          scr_printf("  Worker unavailable. Using SYNC.\n");
        }
        TraceRoom("SSPS2 LOGGER: mode=%s", mode);
        scr_setfontcolor(usb ? 0x0080ff80 : 0x0040dfff);
        scr_printf("\n  [ LOGGING ON ]  %s  /  %s\n", mode, usb ? "USB" : "MEMORY CARD 1");
        if (!usb) scr_printf("  USB unavailable. Saved to card.\n");
      }
      scr_setfontcolor(0x00ffffff);
      return video;
    }
    if (video != RoomVideoMode::Standard || pad.Pressed(PS2Cross)) break;
    usleep(30000);
  }
  if (discBoot) scr_printf("\n  [ USB LOGGING OFF ]\n");
  return video;
}

SessionMode ReadSessionMode()
{
  const CTString path = _fnmApplicationPath + "runtime-session.txt";
  FILE* file = fopen(path, "r");
  if (!file) return PlayByDefault ? SessionMode::Play : SessionMode::None;
  char mode[24];
  const int fields = fscanf(file, "%23s", mode);
  fclose(file);
  if (fields == 1 && strcmp(mode, "single-player") == 0) return SessionMode::SinglePlayer;
  if (fields == 1 && strcmp(mode, "controller-check") == 0) return SessionMode::ControllerCheck;
  if (fields == 1 && strcmp(mode, "play") == 0) return SessionMode::Play;
  if (fields == 1 && strcmp(mode, "resume") == 0) return SessionMode::Resume;
  throw "runtime-session.txt requires single-player, controller-check, play or resume";
}

CTFileName ReadWorldName()
{
  if (PS2IsDiscPath(_fnmApplicationPath)) return CTFILENAME("Levels\\01_Hatshepsut.wld");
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

#ifdef PS2_VORBIS
void VerifyMusic()
{
  const auto path = CTFILENAME("Music\\Hatshepsut\\Peace.ogg");
  WAVEFORMATEX format{};
  {
    CSoundDecoder music(path);
    if (!music.IsOpen()) throw "the Vorbis probe could not open the Hatshepsut track";
    music.GetFormat(format);
    std::vector<char> first(16384), restarted(first.size());
    const INDEX bytes = static_cast<INDEX>(first.size());
    if (music.Decode(first.data(), bytes) != bytes) throw "the Vorbis probe could not read PCM";
    if (std::all_of(first.begin(), first.end(), [](char sample) { return sample == 0; })) {
      throw "the Vorbis probe decoded silence";
    }
    music.Reset();
    if (music.Decode(restarted.data(), bytes) != bytes || restarted != first) {
      throw "the Vorbis probe did not restart at the beginning";
    }
  }
  if (_pSound->SetFormat(CSoundLibrary::SF_22050_16) != CSoundLibrary::SF_22050_16) {
    throw "engine could not open the SPU2 mixer for music";
  }
  {
    CSoundObject music;
    music.Play_t(path, SOF_NONGAME | SOF_MUSIC | SOF_LOOP);
    for (int i = 0; i < 100; ++i) {
      _pSound->UpdateSounds();
      _pSound->MixSounds();
      usleep(10000);
    }
    if (!music.IsPlaying()) throw "the engine mixer stopped the Vorbis stream";
  }
  _pSound->SetFormat(CSoundLibrary::SF_NONE);
  char message[150];
  snprintf(message, sizeof(message), "SSPS2 MUSIC: PASS, decoded and mixed %lu Hz stereo Vorbis",
           static_cast<unsigned long>(format.nSamplesPerSec));
  sio_puts(message);
}
#endif

void FinishGame(CGame* game)
{
  if (_pInput->IsInputEnabled()) _pInput->DisableInput();
  game->End();
  delete game;
  _pGame = nullptr;
}

void VerifyController(CGame& game)
{
  _pInput->EnableInput(static_cast<HWND>(nullptr));
  if (!PS2PadPortOpen(0)) throw "could not open PS2 pad port 1";
  auto* const source = game.gm_lpLocalPlayers[0].lp_pplsPlayerSource;
  if (!source) throw "the game has no local player input source";
  CPlacement3D first;
  bool ready = false;
  float distance = 0, turn = 0;
  for (int frame = 0; frame < 900; ++frame) {
    _pTimer->HandleTimerHandlers();
    game.GameMainLoop();
    const auto* player = _pNetwork->GetLocalPlayerEntity(source);
    if (player && game.GetLivePlayersCount() == 1) {
      const auto& now = player->GetPlacement();
      if (!ready) {
        first = now;
        ready = true;
        sio_puts("SSPS2 CONTROLS: ready");
      }
      const auto delta = now.pl_PositionVector - first.pl_PositionVector;
      distance = std::hypot(delta(1), delta(3));
      turn = std::fabs(std::remainder(now.pl_OrientationAngle(1) - first.pl_OrientationAngle(1), 360.0f));
      if (distance >= 0.5f && turn >= 5.0f) break;
    }
    usleep(15000);
  }
  if (!ready || distance < 0.5f || turn < 5.0f) throw "the pad must move and turn the local player";
  char message[120];
  snprintf(message, sizeof(message), "SSPS2 CONTROLS: PASS, player moved %.2f m and turned %.1f degrees",
           static_cast<double>(distance), static_cast<double>(turn));
  sio_puts(message);
  _pInput->DisableInput();
}

void VerifyNewSession(CGame& game)
{
  const TIME start = _pNetwork->GetGameTime();
  TIME elapsed = 0;
  for (int frame = 0; frame < 300 && elapsed < 3.0f; ++frame) {
    _pTimer->HandleTimerHandlers();
    game.GameMainLoop();
    elapsed = _pNetwork->GetGameTime() - start;
    usleep(15000);
  }
  const long players = game.GetPlayersCount();
  const long live = game.GetLivePlayersCount();
  char message[160];
  snprintf(message, sizeof(message),
           "SSPS2 SESSION: %ld players, %ld live, %.2f simulation seconds, EE heap %ld B",
           players, live, static_cast<double>(elapsed), static_cast<long>(mallinfo().uordblks));
  sio_puts(message);
  if (elapsed < 3.0f || players != 1 || live != 1) {
    throw "the local game did not advance three seconds with a live player";
  }
}

bool browserRequested = false;

void RunLocalSession(CreateGame create, const CTFileName& world, SessionMode mode)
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
  const bool play = mode == SessionMode::Play || mode == SessionMode::Resume;
  if (play) scr_printf("  2/6  Starting sound...\n");
  if (play && _pSound->SetFormat(CSoundLibrary::SF_22050_16) != CSoundLibrary::SF_22050_16) {
    throw "engine could not open the SPU2 mixer";
  }

  if (play) scr_printf("  3/6  Loading level...\n");
  if (mode == SessionMode::Resume) {
    const CTFileName checkpoint = game->GetQuickSaveName(FALSE, TRUE);
    if (!FileExists(checkpoint)) throw "no single-player checkpoint is available to resume";
    sio_puts("SSPS2 SESSION: resuming the latest single-player checkpoint");
    if (!game->LoadGame(checkpoint)) throw "could not resume the checkpoint";
  } else {
    CUniversalSessionProperties properties;
    game->SetSinglePlayerSession(properties.usp_sp);
    sio_puts("SSPS2 SESSION: starting a local single-player game");
    if (!game->NewGame(world, world, properties.usp_sp)) throw "could not start the local game";
    if (play) scr_printf("  4/6  Starting simulation...\n");
    VerifyNewSession(*game);
  }

  if (play) {
    scr_printf("  5/6  Preparing textures and sounds...\n");
    browserRequested = PlayLoadedSession(*game);
  } else {
    if (mode == SessionMode::ControllerCheck) VerifyController(*game);
    RenderLoadedWorld(_pNetwork->ga_World);
  }
  TraceExitStage("stop_session");
  game.reset();
  if (play) {
    TraceExitStage("stop_audio");
    _pSound->SetFormat(CSoundLibrary::SF_NONE);
  }
  sio_puts("SSPS2 SESSION: PASS");
}

} // namespace

int main(int argc, char** argv)
{
  sceSifInitRpc(0);
  init_scr();
  sio_init(115200, 0, 0, 0, 0);
  if (sbv_patch_fileio() == 0) sio_puts("SSPS2 IOP: applied the PS2SDK FILEIO patch");
  const bool discBoot = argc > 0 && PS2IsDiscPath(argv[0]);
  if (discBoot) {
    SifLoadModule("rom0:SIO2MAN", 0, nullptr);
    SifLoadModule("rom0:PADMAN", 0, nullptr);
    if (SifLoadModule("rom0:MCMAN", 0, nullptr) >= 0) {
      SifLoadModule("rom0:MCSERV", 0, nullptr);
      // MCMAN refuses file access until a card's insertion has been seen.
      // Two queries: the first reports the newly inserted card.
      if (mcInit(MC_TYPE_MC) >= 0) {
        int type = 0, freeKb = 0, format = 0, result = 0;
        for (int query = 0; query < 2; ++query) {
          mcGetInfo(0, 0, &type, &freeKb, &format);
          mcSync(0, nullptr, &result);
        }
        char message[80];
        snprintf(message, sizeof(message), "SSPS2 IOP: memory card 1 type %d formatted %d free %d KB, info %d",
                 type, format, freeKb, result);
        sio_puts(message);
      }
      const int made = mkdir("mc0:/SSAM", 0777);
      if (made < 0) {
        char message[64];
        snprintf(message, sizeof(message), "SSPS2 IOP: mc0:/SSAM mkdir %d errno %d", made, errno);
        sio_puts(message);
      }
    }
    SetTraceLogFile("mc0:/SSAM/SSPS2LOG.TXT");
    TraceRoom("SSPS2 LOG: build " PS2_BUILD_ID);
  }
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
    if (PlayByDefault) {
      SetRoomVideoMode(ReadStartupVideoMode(discBoot));
      scr_printf("\n  1/6  Preparing game...\n");
    }
    const SessionMode mode = ReadSessionMode();
    const CTFileName world = mode == SessionMode::Resume ? CTFileName() : ReadWorldName();
    if (mode != SessionMode::None) {
      RunLocalSession(create, world, mode);
    } else {
      LoadWorld(world);
    }
    if (!PlayByDefault) {
      VerifyMixer();
#ifdef PS2_VORBIS
      VerifyMusic();
#endif
    }
    TraceExitStage("end_engine");
    SE_EndEngine();
    TraceExitStage("disable_stream_handling");
    CTStream::DisableStreamHandling();
    const unsigned discarded = PS2DiscardedRpcCompletions();
    if (discarded != 0) {
      char message[96];
      snprintf(message, sizeof(message), "SSPS2 IOP: ignored %u completions with no pending RPC", discarded);
      sio_puts(message);
    }
    // The disc build has no reliable caller to resume on an OPL launch.
    // Finish all filesystem work before the non-returning BIOS handoff.
    if (discBoot && browserRequested) {
      TraceRoom("SSPS2 EXIT: engine shutdown complete, requesting PS2 Browser");
      TraceExitStage("exec_osd");
      FlushTraceLog();
      char browser[] = "Browser";
      char* args[] = {browser, nullptr};
      ExecOSD(1, args);
    }
    TraceExitStage("return_to_loader");
    TraceRoom("SSPS2 RUNTIME: PASS, engine startup and shutdown");
    FlushTraceLog();
    scr_printf("SSPS2 RUNTIME: PASS\n");
  } catch (const char* error) {
    TraceRoom("SSPS2 RUNTIME: FAIL");
    TraceRoom("%s", error);
    FlushTraceLog();
    scr_printf("%s\n", error);
    return 1;
  }
  sleep(2);
  return 0;
}
