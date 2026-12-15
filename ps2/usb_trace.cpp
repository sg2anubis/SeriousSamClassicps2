#include "usb_trace.h"
#include <cstdio>
#include <cstring>
#include <strings.h>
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
  const int flags = usbLogStarted ? FIO_O_WRONLY : FIO_O_WRONLY | FIO_O_CREAT;
  const int fd = fileXioOpen(UsbLogPath, flags, 0666);
  // May run on the EE worker. Only the main thread can call TraceRoom.
  if (fd < 0) return false;
  const int seek = fileXioLseek(fd, 0, SEEK_END);
  const int written = seek >= 0 ? fileXioWrite(fd, data, static_cast<int>(size)) : 0;
  // Closing the FatFs file flushes data and updates its directory entry.
  const int closed = fileXioClose(fd);
  usbLogStarted = written == static_cast<int>(size) && closed >= 0;
  return usbLogStarted;
}

bool PreservePrevious()
{
  // Scan once for the next unused 8.3 name. Never truncate an existing file.
  const int dir=fileXioDopen("mass:/SSAM");
  if (dir<0) return false;
  unsigned next=1;
  bool found=false;
  iox_dirent_t entry{};
  int rc;
  while ((rc=fileXioDread(dir,&entry))>0) {
    const char* s=entry.name;
    if (!strcasecmp(s,"SSPS2LOG.TXT")) found=true;
    if (strlen(s)!=12 || strncasecmp(s,"RUN",3) || strcasecmp(s+8,".TXT")) continue;
    unsigned id=0;
    for (int i=3;i<8;++i) {
      if (s[i]<'0'||s[i]>'9') { id=0; break; }
      id=id*10+unsigned(s[i]-'0');
    }
    if (id>=next) next=id+1;
  }
  if (fileXioDclose(dir)<0 || rc<0) return false;
  if (!found) return true;
  if (next>99999) return false;
  char archive[48];
  snprintf(archive,sizeof(archive),"mass:/SSAM/RUN%05u.TXT",next);
  if (fileXioRename(UsbLogPath,archive)!=0) return false;
  TraceRoom("SSPS2 ARCHIVE: previous=%s",archive);
  return true;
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
    if (!PreservePrevious()) TraceRoom("SSPS2 ARCHIVE: rename unavailable, appending session");
    SetUsbTraceLogWriter(AppendUsbLog);
    TraceRoom("SSPS2 LOG: writing to %s", UsbLogPath);
  }
  // FlushTraceLog can recover a failed USB write by saving to mc0.
  if (!FlushTraceLog()) return TraceDestination::WriteFailed;
  return usbLogStarted ? TraceDestination::Usb : TraceDestination::MemoryCard;
}
