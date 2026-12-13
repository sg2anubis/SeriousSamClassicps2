#include "usb_trace.h"
#include <Engine/Engine.h>
#include "room_render.h"

// Keep the USB driver RPC separate from the existing Newlib disc and card I/O.
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <io_common.h>
#undef NEWLIB_PORT_AWARE
#include <loadfile.h>
#include <sbv_patches.h>
#include <smod.h>
#include <unistd.h>

extern "C" {
extern unsigned char iomanX_irx[], fileXio_irx[], usbd_irx[], bdm_irx[],
    bdmfs_fatfs_irx[], usbmass_bd_irx[];
extern unsigned int size_iomanX_irx, size_fileXio_irx, size_usbd_irx, size_bdm_irx,
    size_bdmfs_fatfs_irx, size_usbmass_bd_irx;
}

namespace {
constexpr const char* UsbLogPath = "mass:/SSAM/SSPS2LOG.TXT";
bool usbLogStarted = false;

bool LoadModule(const char* name, void* image, unsigned size)
{
  smod_mod_info_t module{};
  if (smod_get_mod_by_name(name, &module)) return true;
  int status = 0;
  const int id = SifExecModuleBuffer(image, size, 0, nullptr, &status);
  TraceRoom("SSPS2 USB: %s module %d, status %d", name, id, status);
  return id >= 0 && status == 0;
}

bool AppendUsbLog(const char* data, std::size_t size)
{
  const int flags = usbLogStarted ? FIO_O_WRONLY : FIO_O_WRONLY | FIO_O_CREAT | FIO_O_TRUNC;
  const int fd = fileXioOpen(UsbLogPath, flags, 0666);
  if (fd < 0) {
    TraceRoom("SSPS2 USB: open log failed (%d)", fd);
    return false;
  }
  const int seek = usbLogStarted ? fileXioLseek(fd, 0, SEEK_END) : 0;
  const int written = seek >= 0 ? fileXioWrite(fd, data, static_cast<int>(size)) : 0;
  // Closing the FatFs file flushes data and updates its directory entry.
  const int closed = fileXioClose(fd);
  usbLogStarted = written == static_cast<int>(size) && closed >= 0;
  if (!usbLogStarted) TraceRoom("SSPS2 USB: log fd %d, seek %d, write %d/%u, close %d",
                                fd, seek, written, static_cast<unsigned>(size), closed);
  return usbLogStarted;
}

bool OpenUsbLog()
{
  if (sbv_patch_enable_lmb() < 0
      || !LoadModule("iomanx", iomanX_irx, size_iomanX_irx)
      || !LoadModule("fileXio", fileXio_irx, size_fileXio_irx)
      || !LoadModule("usbd", usbd_irx, size_usbd_irx)
      || !LoadModule("bdm", bdm_irx, size_bdm_irx)
      || !LoadModule("bdmff", bdmfs_fatfs_irx, size_bdmfs_fatfs_irx)
      || !LoadModule("usbmass_bd", usbmass_bd_irx, size_usbmass_bd_irx)
      || fileXioInit() < 0) return false;

  int dir = 0;
  for (int attempt = 0; attempt < 16; ++attempt) {
    fileXioMkdir("mass:/SSAM", 0777);
    dir = fileXioDopen("mass:/SSAM");
    if (dir >= 0) {
      const int closed = fileXioDclose(dir);
      if (closed >= 0) return true;
      TraceRoom("SSPS2 USB: close log directory failed (%d)", closed);
      return false;
    }
    if (attempt < 15) usleep(100000);
  }
  TraceRoom("SSPS2 USB: log directory unavailable (%d)", dir);
  return false;
}
} // namespace

TraceDestination StartUsbTrace()
{
  if (!OpenUsbLog()) {
    TraceRoom("SSPS2 LOG: USB unavailable, using memory card");
  } else {
    SetUsbTraceLogWriter(AppendUsbLog);
    TraceRoom("SSPS2 LOG: writing to %s", UsbLogPath);
  }
  // FlushTraceLog can recover a failed USB write by saving to mc0.
  if (!FlushTraceLog()) return TraceDestination::WriteFailed;
  return usbLogStarted ? TraceDestination::Usb : TraceDestination::MemoryCard;
}
