#include <Engine/StdH.h>
#include <Engine/Base/CRC.h>

#include <debug.h>
#include <sifrpc.h>
#include <sio.h>
#include <unistd.h>

namespace {

constexpr char FixturePath[] = "Levels/TechTest.wld";
UBYTE readBuffer[16 * 1024];

bool BuildWorldPath(const char* executable, char* path, size_t size)
{
  const char* root = "mass:/";
  size_t rootLength = strlen(root);
  if (executable) {
    const char* separator = strrchr(executable, '/');
    if (!separator) {
      separator = strchr(executable, ':');
    }
    if (separator) {
      root = executable;
      rootLength = separator - executable + 1;
    }
  }
  if (rootLength + sizeof(FixturePath) > size) {
    return false;
  }
  memcpy(path, root, rootLength);
  memcpy(path + rootLength, FixturePath, sizeof(FixturePath));
  return true;
}

const char* InspectWorld(FILE* file, long& length, ULONG& crc)
{
  char header[12];
  const size_t headerBytes = fread(header, 1, sizeof(header), file);
  if (headerBytes < 4) {
    return "could not read the world header";
  }
  const bool hasVersion = memcmp(header, "BUIV", 4) == 0;
  const size_t worldOffset = hasVersion ? 8 : 0;
  if (headerBytes < worldOffset + 4 || memcmp(header + worldOffset, "WRLD", 4) != 0) {
    return "missing WRLD signature";
  }
  if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0
      || fseek(file, 0, SEEK_SET) != 0) {
    return "could not seek the world file";
  }

  CRC_Start(crc);
  long bytesRead = 0;
  size_t count;
  while ((count = fread(readBuffer, 1, sizeof(readBuffer), file)) != 0) {
    CRC_AddBlock(crc, readBuffer, count);
    bytesRead += count;
  }
  if (ferror(file) || bytesRead != length) {
    return "world read did not match the file length";
  }
  CRC_Finish(crc);
  return nullptr;
}

void PrintStage(const char* message)
{
  scr_printf("%s\n", message);
  sio_puts(message);
}

} // namespace

int main(int argc, char** argv)
{
  sceSifInitRpc(0);
  init_scr();
  sio_init(115200, 0, 0, 0, 0);

  char path[MAX_PATH];
  if (!BuildWorldPath(argc > 0 ? argv[0] : nullptr, path, sizeof(path))) {
    PrintStage("SSPS2 WORLD: fixture path is too long");
    sleep(3);
    return 1;
  }
  PrintStage(path);

  const char* failure = "could not open the fixture";
  long length = 0;
  ULONG crc = 0;
  FILE* const file = fopen(path, "rb");
  if (file) {
    failure = InspectWorld(file, length, crc);
    fclose(file);
  }

  char message[128];
  if (failure) {
    snprintf(message, sizeof(message), "SSPS2 WORLD: FAIL, %s", failure);
  } else {
    snprintf(message, sizeof(message), "SSPS2 WORLD: PASS, bytes=%ld crc32=%08lx",
             length, static_cast<unsigned long>(crc));
  }
  PrintStage(message);
  sleep(3);
  return failure ? 1 : 0;
}
