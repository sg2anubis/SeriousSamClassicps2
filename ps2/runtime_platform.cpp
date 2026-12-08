#include <Engine/Engine.h>

#include <sifcmd.h>
#include <sifrpc.h>
#include <unistd.h>

namespace {

SifCmdHandler_t finishRpc;
volatile unsigned discardedRpcCompletions;

void FinishPendingRpc(void* packet, void* data)
{
  const auto* completion = static_cast<const SifRpcRendPkt_t*>(packet);
  // The SDK completion callback frees the client's outstanding packet.
  // A late completion can arrive after that packet has already been freed.
  if (!completion->cd || !completion->cd->hdr.pkt_addr) {
    discardedRpcCompletions = discardedRpcCompletions + 1;
    return;
  }
  finishRpc(packet, data);
}

} // namespace

extern "C" void __real_sceSifAddCmdHandler(int command, SifCmdHandler_t handler, void* data);

extern "C" void __wrap_sceSifAddCmdHandler(int command, SifCmdHandler_t handler, void* data)
{
  if (static_cast<unsigned>(command) == SIF_CMD_RPC_END) {
    finishRpc = handler;
    handler = FinishPendingRpc;
  }
  __real_sceSifAddCmdHandler(command, handler, data);
}

unsigned PS2DiscardedRpcCompletions()
{
  return discardedRpcCompletions;
}

ULONG DetermineDesktopWidth()
{
  return 640;
}

// The runtime probe leaves video in GAT_NONE while the GS viewer has its own draw path.
BOOL CGfxLibrary::InitDriver_OGL(BOOL) { return FALSE; }
void CGfxLibrary::PlatformEndDriver_OGL() {}
BOOL CGfxLibrary::CreateContext_OGL(HDC) { return FALSE; }
void* CGfxLibrary::OGL_GetProcAddress(const char*) { return nullptr; }
BOOL CGfxLibrary::SetupPixelFormat_OGL(HDC, BOOL) { return FALSE; }
BOOL CGfxLibrary::SetCurrentViewport_OGL(CViewPort*) { return FALSE; }

void CTimer::Sleep(ULONG milliseconds)
{
  if (milliseconds >= 1000) ::sleep(milliseconds / 1000);
  if (milliseconds % 1000 != 0) ::usleep((milliseconds % 1000) * 1000);
}
