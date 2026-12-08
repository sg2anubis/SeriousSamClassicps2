#include <Engine/StdH.h>
#include <Engine/Base/CRC.h>
#include <Engine/Base/Lists.h>

#include <debug.h>
#include <sifrpc.h>
#include <sio.h>
#include <unistd.h>

static_assert(sizeof(void*) == 4 && sizeof(int) == 4 && sizeof(long) == 4,
              "The engine boot target expects the EE n32 ABI");
static_assert(alignof(double) == 8 && alignof(long long) == 8,
              "Unexpected EE alignment for 64-bit fields");
static_assert(sizeof(INDEX) == 4 && sizeof(FLOAT) == 4,
              "Unexpected size for engine data fields");
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
              "The PS2 data path expects little-endian EE code");

namespace {

void PrintStage(const char* message)
{
  scr_printf("%s\n", message);
  sio_puts(message);
}

bool CheckEngineCRC()
{
  UBYTE input[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  ULONG crc;
  CRC_Start(crc);
  CRC_AddBlock(crc, input, sizeof(input));
  CRC_Finish(crc);
  return crc == 0xcbf43926u;
}

bool CheckEngineList()
{
  CListHead list;
  CListNode first;
  CListNode last;
  list.AddHead(first);
  list.AddTail(last);
  const bool orderIsCorrect = list.Count() == 2
    && &list.Head() == &first && &list.Tail() == &last;
  list.RemAll();
  return orderIsCorrect && list.IsEmpty();
}

} // namespace

int main()
{
  sceSifInitRpc(0);
  init_scr();
  sio_init(115200, 0, 0, 0, 0);
  PrintStage("SSPS2: EE boot probe started");

  const bool crcPassed = CheckEngineCRC();
  PrintStage(crcPassed ? "SSPS2: engine CRC OK" : "SSPS2: engine CRC FAILED");
  const bool listPassed = CheckEngineList();
  PrintStage(listPassed ? "SSPS2: engine list OK" : "SSPS2: engine list FAILED");

  const bool passed = crcPassed && listPassed;
  PrintStage(passed ? "SSPS2: PASS, exiting" : "SSPS2: FAIL, exiting");
  // Leave the result visible on a TV before returning through the SDK.
  sleep(3);
  return passed ? 0 : 1;
}
