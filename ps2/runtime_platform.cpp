#include <Engine/Engine.h>

#include <unistd.h>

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
