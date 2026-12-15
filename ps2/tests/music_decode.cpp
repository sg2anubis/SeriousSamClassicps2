// Host regression check. Pass MUSIC.PAK and a disposable WAV path.
#include "../ima_stereo.h"
#include <cstdio>
#include <cstring>
#include <cassert>
#include <cstdint>
#include <vector>
extern "C" {
struct Info { int64_t frames; int rate, channels, format, sections, seekable; };
void* sf_open(const char*,int,Info*);
long long sf_readf_short(void*,short*,long long);
int sf_close(void*);
}
int main(int argc,char**argv){
 assert(argc==3);
 auto* f=fopen(argv[1],"rb"); assert(f);
 unsigned hdr[2];assert(fread(hdr,8,1,f));assert(hdr[0]==0x3153554d);
 unsigned long total=0;
 for(unsigned t=0;t<hdr[1];t++){
  unsigned h[32];
  fseek(f,8+t*128,SEEK_SET);assert(fread(h,128,1,f));assert(h[24]==22050 && h[26]==2048);
  unsigned frames=h[25], size=h[28]*2048;
  std::vector<unsigned char> raw(size);
  fseek(f,h[27]*2048,SEEK_SET);assert(fread(raw.data(),size,1,f));
  unsigned char w[60]="RIFF";
  auto set=[&](int off,unsigned x,int n=4){memcpy(w+off,&x,n);};
  set(4,size+52);memcpy(w+8,"WAVEfmt ",8);set(16,20);set(20,17,2);set(22,2,2);set(24,22050);set(28,22125);set(32,2048,2);set(34,4,2);set(36,2,2);set(38,2041,2);memcpy(w+40,"fact",4);set(44,4);set(48,frames);memcpy(w+52,"data",4);set(56,size);
  auto* wav=fopen(argv[2],"wb");assert(wav);fwrite(w,60,1,wav);fwrite(raw.data(),size,1,wav);fclose(wav);
  Info cfg{};auto* sf=sf_open(argv[2],16,&cfg);assert(sf);
  std::vector<short> pcm(frames*2);
  assert(sf_readf_short(sf,pcm.data(),frames)==frames);sf_close(sf);
  int p[2]{},ix[2]{};short out[2];
  for(unsigned j=0;j<frames;j++){
   IMAStereo(raw.data()+j/2041*2048,j%2041,p,ix,out);
   if(memcmp(out,&pcm[j*2],4)){printf("diff %s %u %d %d\n",(char*)h,j,out[0],pcm[2*j]);return 1;}
  }
  total+=frames;
 }
 printf("%u tracks %lu stereo frames decoded identically\n",hdr[1],total);
}