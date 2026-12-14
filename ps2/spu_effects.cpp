#include "spu_effects.h"
#include "DataPath.h"
#include <audsrv.h>
#include <kernel.h>
#include <sifrpc.h>
#include <timer.h>
#include <malloc.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <Engine/StdH.h>
#include <Engine/Sound/SoundData.h>
#include <Engine/Sound/SoundObject.h>

void TraceRoom(const char*, ...);
bool ps2RequestSpu = true;
PS2TickCosts ps2TickCosts{};
bool ps2InsideTick = false;
PS2TickScope::PS2TickScope(unsigned& v): dst(v), start(ps2InsideTick ? GetTimerSystemTime() : 0) {}
PS2TickScope::~PS2TickScope() {
  if (!start) return;
  u32 sec, us;
  TimerBusClock2USec(GetTimerSystemTime()-start, &sec, &us);
  dst += sec*1000000u + us;
}

namespace {
struct Entry {
  char name[96];
  unsigned hash, offset, size, rate;
  unsigned short pitch;
  unsigned char flags, channels;
  unsigned loop, samples, reserved;
};
static_assert(sizeof(Entry)==128);
constexpr unsigned Count = 31;
Entry bank[Count];
audsrv_adpcm_t handles[Count];
struct Voice { unsigned id, serial, pitch, volume; };
struct Owner { CSoundObject* sound; bool seen; };
Owner owners[8];
alignas(64) Voice voices[8], previous[8];
alignas(64) unsigned response[16];
alignas(64) struct t_SifRpcClientData client;
bool active;
unsigned starts, batches, errors, peak, serial, bytes, envelopeMask;

bool Submit() {
  PS2TickScope time(ps2TickCosts.voices);
  response[0]=0;
  bool ok=sceSifCallRpc(&client, 0x190, 0, voices, sizeof(voices), response, 8, nullptr, nullptr)>=0
      && response[0]==0x190;
  if (ok) envelopeMask |= response[1];
  return ok;
}

bool Read(int fd, void* buf, unsigned size) {
  auto* p=static_cast<unsigned char*>(buf);
  while (size) {
    int n=read(fd,p,size);
    if (n<=0) return false;
    p+=n;
    size-=n;
  }
  return true;
}

// The SFX1 table is sorted by hash. Upload in file order to avoid seeking
// across the disc, retaining only metadata and stable audsrv IDs on EE.
bool Upload(int fd) {
  unsigned h[8];
  if (!Read(fd,h,sizeof(h)) || h[0]!=0x31584653 || h[1]!=1 || h[2]!=Count ||
      h[3]!=128 || h[4]!=32 || h[5]!=4096 || h[6]>1500000 || h[7]<h[6] ||
      !Read(fd,bank,sizeof(bank))) return false;
  if (lseek(fd,h[5],SEEK_SET)!=long(h[5])) return false;
  unsigned cursor=0;
  for (unsigned j=0;j<Count;++j) {
    unsigned i=0;
    while (i<Count && bank[i].offset!=cursor) ++i;
    if (i==Count) return false;
    auto& e=bank[i];
    if (!memchr(e.name,0,96) || e.channels!=1 || (e.flags&6)!=2 || !e.rate || e.rate>48000 ||
        !e.pitch || !e.samples || e.size<32 || e.size>131072 || (e.size&15) ||
        e.samples>(e.size/16-1)*28) return false;
    const unsigned size=(e.size+63)&~63u;
    if (cursor+size>h[6]) return false;
    auto* p=static_cast<unsigned*>(memalign(64,size+64));
    if (!p) return false;
    p[0]=0x4d435041; p[1]=0x101 | ((e.flags&1)<<16);
    p[2]=e.pitch; p[3]=e.samples;
    bool ok=Read(fd,p+4,size);
    if (ok) {
      SyncDCache(p,p+size/4+4);
      ok=audsrv_load_adpcm(&handles[i],p,size+16)==0 && handles[i].pitch==e.pitch;
    }
    free(p);
    handles[i].buffer=nullptr;
    if (!ok) return false;
    cursor+=size;
  }
  bytes=cursor;
  return cursor==h[6];
}
unsigned Gain(float v) {
  return !(v>0) ? 0 : v>=1 ? 0x3fff : unsigned(v*16383);
}
}
bool PS2BankStart(const char* root) {
  if (active || !ps2RequestSpu) return active;
  char path[512];
  if (!PS2BuildDataPath(root,PS2IsDiscPath(root)?"SFXBANK.PAK;1":"SFXBANK.PAK",path,sizeof(path))) return false;
  int fd=open(path,O_RDONLY);
  if (fd<0) return false;
  active=sceSifBindRpc(&client,0x870884e,0)>=0 && client.server && Submit()
      && audsrv_adpcm_init()==0 && Upload(fd);
  close(fd);
  return active;
}
bool PS2BankAttach(CSoundData& sd) {
  if (!active) return false;
  for (unsigned i=0;i<Count;++i) {
    auto& e=bank[i];
    if (stricmp(sd.GetName(),e.name)) continue;
    // Low bits are engine flags. The upper word is the bank index.
    sd.sd_ulFlags=PS2Resident | (i<<16);
    sd.sd_slBufferSampleSize=e.samples;
    sd.sd_wfeFormat.nSamplesPerSec=e.rate;
    return true;
  }
  return false;
}
void PS2BankBegin() {
  for (auto& o:owners) o.seen=false;
}
void PS2BankForget(CSoundObject* so) {
  for (auto& o:owners) if (o.sound==so) o={};
}
void PS2BankVoice(CSoundObject& so,float master) {
  if (so.so_fDelayed<so.so_sp.sp_fDelay) return;
  unsigned sample=so.so_pCsdLink->sd_ulFlags>>16;
  if (sample>=Count) return;
  auto& e=bank[sample];
  unsigned vol=Gain(so.so_sp.sp_fLeftVolume*master) | (Gain(so.so_sp.sp_fRightVolume*master)<<16);
  if (!vol) return;
  int slot=-1;
  for (int i=0;i<8;i++) {
    if (owners[i].sound==&so) { slot=i; break; }
    if (!owners[i].seen && (slot<0 || !owners[i].sound)) slot=i;
  }
  if (slot<0) return;
  auto& v=voices[slot];
  if (owners[slot].sound!=&so) {
    v.serial=++serial;
    ++starts;
  }
  owners[slot]={&so,true};
  v.id=reinterpret_cast<unsigned>(&handles[sample]);
  float pitch=e.pitch*so.so_sp.sp_fPitchShift;
  v.pitch=pitch>=16383 ? 16383 : pitch>1 ? unsigned(pitch) : 1;
  v.volume=vol;
}
void PS2BankCommit() {
  if (!active) return;
  unsigned used=0;
  for (int i=0;i<8;i++) {
    if (owners[i].seen) ++used;
    else { owners[i]={}; voices[i]={}; }
  }
  if (used>peak) peak=used;
  if (!memcmp(voices,previous,sizeof(voices))) return;
  ++batches;
  if (Submit()) memcpy(previous,voices,sizeof(voices));
  else { ++errors; memset(previous,0xff,sizeof(previous)); }
}
void PS2BankStop() {
  PS2BankBegin();
  PS2BankCommit();
}
void PS2BankReport() {
  TraceRoom("SSPS2 SPU END: active=%u bytes=%u starts=%u peak=%u batches=%u errors=%u env_mask=%02x",
            unsigned(active),bytes,starts,peak,batches,errors,envelopeMask);
}
