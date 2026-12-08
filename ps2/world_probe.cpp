#include <Engine/StdH.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/FileSystem.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/Unzip.h>

#include <debug.h>
#include <sifrpc.h>
#include <sio.h>
#include <unistd.h>

namespace {

void PrintStage(const char* message)
{
  scr_printf("%s\n", message);
  sio_puts(message);
}

void InspectWorld()
{
  const CTFileName archive = _fnmApplicationPath + "TechTest.gro";
  if (CFileSystem::Exists(archive)) {
    UNZIPAddArchive(archive);
    UNZIPReadDirectoriesReverse_t();
  }

  CTFileStream stream;
  stream.Open_t(CTFILENAME("Levels\\TechTest.wld"));
  if (stream.PeekID_t() == CChunkID("BUIV")) {
    stream.GetID_t();
    INDEX version;
    stream >> version;
  }
  stream.ExpectID_t("WRLD");

  // Read every byte so the check also verifies the archive's decoded contents.
  const ULONG crc = stream.CTStream::GetStreamCRC32_t();
  char message[160];
  snprintf(message, sizeof(message), "SSPS2 WORLD: PASS, bytes=%ld crc32=%08lx",
           static_cast<long>(stream.GetStreamSize()), static_cast<unsigned long>(crc));
  PrintStage(message);
}

} // namespace

int main(int argc, char** argv)
{
  sceSifInitRpc(0);
  init_scr();
  sio_init(115200, 0, 0, 0, 0);

  _pFileSystem = CFileSystem::GetInstance(argc > 0 ? argv[0] : nullptr, "serioussam");
  char dataRoot[MAX_PATH];
  _pFileSystem->GetUserDirectory(dataRoot, sizeof(dataRoot));
  _fnmApplicationPath = CTString(dataRoot);
  _fnmUserDir = _fnmApplicationPath;
  PrintStage(dataRoot);

  CTStream::EnableStreamHandling();
  int status = 0;
  try {
    InspectWorld();
  } catch (const char* error) {
    PrintStage("SSPS2 WORLD: FAIL");
    PrintStage(error);
    status = 1;
  }
  CTStream::DisableStreamHandling();
  delete _pFileSystem;
  _pFileSystem = nullptr;
  sleep(3);
  return status;
}
