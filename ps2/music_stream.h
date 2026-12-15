#pragma once
extern bool ps2StreamMusic;
bool PS2MusicIdle(bool wait);
bool PS2ZoneIdle(bool wait);
void PS2MusicStats();

struct PS2Music {
  unsigned rate=0, length=0, lba=0, cursor=0;
  unsigned char* cache=nullptr;
  int first[2]={-1,-1};
  int predictor[2]{}, index[2]{};
  bool Open(const char* name, const char* root);
  unsigned Decode(void* output, unsigned bytes);
  ~PS2Music();
};
