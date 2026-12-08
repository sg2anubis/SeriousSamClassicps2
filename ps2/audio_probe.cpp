#include <Engine/StdH.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/FileSystem.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Unzip.h>
#include <Engine/Sound/Wave.h>

#include "audio_output.h"

#include <debug.h>
#include <sifrpc.h>
#include <sio.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

namespace {

void VerifyAudio()
{
  UNZIPAddArchive(_fnmApplicationPath + "1_00c.gro");
  UNZIPReadDirectoriesReverse_t();
  CTFileStream source;
  source.Open_t(CTFILENAME("Sounds\\Menu\\Select.wav"));
  PCMWaveInput reader;
  WAVEFORMATEX format = reader.LoadInfo_t(&source);
  format.wBitsPerSample = 16;
  const unsigned bytes = reader.DetermineBufferSize(format);
  if (!bytes || bytes % sizeof(SWORD)) throw "invalid menu sample size";
  std::vector<SWORD> pcm(bytes / sizeof(SWORD));
  reader.LoadData_t(&source, pcm.data(), format);
  if (std::all_of(pcm.begin(), pcm.end(), [](SWORD sample) { return sample == 0; })) {
    throw "the decoded menu sample is silent";
  }

  const CTString module = _fnmApplicationPath + "audsrv.irx";
  PS2AudioOutput output(module, format.nSamplesPerSec, format.nChannels);
  output.Play(pcm.data(), bytes);
  output.Flush();
  char message[160];
  snprintf(message, sizeof(message), "SSPS2 AUDIO: PASS, streamed %u PCM bytes at %lu Hz through SPU2", bytes,
           static_cast<unsigned long>(format.nSamplesPerSec));
  sio_puts(message);
  scr_printf("SSPS2 AUDIO: PASS\n");
  usleep(150000);
}

} // namespace

int main(int argc, char** argv)
{
  sceSifInitRpc(0);
  init_scr();
  sio_init(115200, 0, 0, 0, 0);
  _pFileSystem = CFileSystem::GetInstance(argc > 0 ? argv[0] : nullptr, "serioussam");
  char directory[MAX_PATH];
  _pFileSystem->GetUserDirectory(directory, sizeof(directory));
  _fnmApplicationPath = CTString(directory);
  _fnmUserDir = _fnmApplicationPath;
  CTStream::EnableStreamHandling();
  int status = 0;
  try {
    VerifyAudio();
  } catch (const char* error) {
    char message[192];
    snprintf(message, sizeof(message), "SSPS2 AUDIO: FAIL, %s", error);
    sio_puts(message);
    scr_printf("SSPS2 AUDIO: FAIL, %s\n", error);
    status = 1;
  }
  CTStream::DisableStreamHandling();
  delete _pFileSystem;
  _pFileSystem = nullptr;
  sleep(3);
  return status;
}
