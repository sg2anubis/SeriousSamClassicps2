#include "music_stream.h"
#include "ima_stereo.h"
#include "spu_effects.h"
#include "DataPath.h"
#include <kernel.h>
#include <libcdvd.h>
#include <malloc.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include <cstdlib>

void TraceRoom(const char*, ...);
bool ps2StreamMusic=true;
namespace {
constexpr unsigned Frames=2041, Page=8, Sector=2048;
struct Track {
  char name[96];
  unsigned rate,frames,block,start,sectors,pad[3];
};
static_assert(sizeof(Track)==128);
struct Directory { unsigned magic,count; Track entry[95]; };
Directory directory{};
unsigned base, sectors, opened, requests, prefetched, waits, failures, samples;
PS2Music* pending=nullptr;
unsigned filling, target, amount;
sceCdRMode mode{4,SCECdSpinNom,SCECdSecS2048,0};

bool LoadDirectory()
{
  if (base) return true;
  sceCdlFILE file{};
  if (!sceCdInit(SCECdINIT) || !sceCdSearchFile(&file,"\\MUSIC.PAK;1")) return false;
  int fd=open("cdrom0:/MUSIC.PAK;1",O_RDONLY);
  if (fd<0) return false;
  int n=read(fd,&directory,sizeof(directory));
  close(fd);
  if (n!=int(sizeof(directory)) || directory.magic!=0x3153554d || directory.count>95) return false;
  sectors=file.size/Sector;
  base=file.lsn;
  return true;
}
bool Queue(PS2Music& m,unsigned pos,bool urgent)
{
  if (!PS2MusicIdle(urgent) || !PS2ZoneIdle(urgent)) return false;
  unsigned count=(m.length+Frames-1)/Frames-pos;
  if (count>Page) count=Page;
  unsigned slot=(pos/Page)&1;
  auto* dest=m.cache+slot*Page*Sector;
  if (!sceCdRead(m.lba+pos,count,dest,&mode)) return false;
  m.first[slot]=-1;
  pending=&m;
  filling=slot;
  target=pos;
  amount=count;
  ++requests;
  if (!urgent) ++prefetched;
  return true;
}
}
bool PS2MusicIdle(bool wait)
{
  if (!pending) return true;
  if (sceCdSync(wait?0:1)!=0) return false;
  auto* p=pending;
  pending=nullptr;
  if (sceCdGetError()!=SCECdErNO) { ++failures; return true; }
  auto* data=p->cache+filling*Page*Sector;
  InvalidDCache(data,data+amount*Sector);
  p->first[filling]=int(target);
  return true;
}
bool PS2Music::Open(const char* name,const char* root)
{
  if (!ps2StreamMusic || !PS2IsDiscPath(root) || !LoadDirectory()) return false;
  char key[96];
  // ExpandFilePath maps the engine's legacy MP3 names to the Ogg assets.
  for (const char* p=name;*p;++p) {
    if (!strncasecmp(p,"music/",6) || !strncasecmp(p,"music\\",6)) { name=p; break; }
  }
  if (strlen(name)>=sizeof(key)) return false;
  strcpy(key,name);
  for (char* p=key;*p;++p) if (*p=='\\') *p='/';
  for (unsigned i=0;i<directory.count;i++) {
    auto& t=directory.entry[i];
    if (!memchr(t.name,0,96) || strcasecmp(t.name,key)) continue;
    if (t.rate!=22050 || t.block!=Sector || !t.frames || t.start<6 || t.start>=sectors ||
        t.sectors>sectors-t.start || (t.frames-1)/Frames>=t.sectors) return false;
    rate=t.rate; length=t.frames; lba=base+t.start;
    ++opened;
    return true;
  }
  return false;
}
PS2Music::~PS2Music()
{
  if (pending==this) PS2MusicIdle(true);
  free(cache);
}
unsigned PS2Music::Decode(void* output,unsigned bytes)
{
  if (!cache) {
    cache=static_cast<unsigned char*>(memalign(64,2*Page*Sector));
    if (!cache) { ++failures; return 0; }
  }
  unsigned done=0;
  auto* out=static_cast<short*>(output);
  while (done<bytes/4 && cursor<length) {
    unsigned sector=cursor/Frames, start=sector/Page*Page, slot=(sector/Page)&1;
    PS2MusicIdle(false);
    if (first[slot]!=int(start)) {
      PS2TickScope readTime(ps2TickCosts.read);
      ++waits;
      PS2MusicIdle(true);
      if (first[slot]!=int(start)) {
        if (!Queue(*this,start,true) || !PS2MusicIdle(true) || first[slot]!=int(start)) {
          ++failures;
          break;
        }
      }
    }
    // Queue the next 0.74 seconds while playing the current page.
    unsigned next=start+Page;
    if (next*Frames<length && first[slot^1]!=int(next) && !pending) Queue(*this,next,false);
    const auto* block=cache+Sector*(slot*Page+sector-start);
    unsigned pos=cursor%Frames;
    while (pos<Frames && done<bytes/4 && cursor<length) {
      IMAStereo(block,pos++,predictor,index,out+2*done);
      ++cursor; ++done;
    }
  }
  samples+=done;
  return done*4;
}
void PS2MusicStats()
{
  TraceRoom("SSPS2 MUSIC: mode=%s opens=%u samples=%u reads=%u ahead=%u waits=%u errors=%u",
            ps2StreamMusic?"IMA":"VORBIS",opened,samples,requests,prefetched,waits,failures);
}
