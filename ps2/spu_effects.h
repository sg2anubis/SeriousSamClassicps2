#pragma once
class CSoundData;
class CSoundObject;
constexpr unsigned PS2Resident = 0x100;
extern bool ps2RequestSpu;
bool PS2BankStart(const char* root);
bool PS2BankAttach(CSoundData& sound);
void PS2BankBegin();
void PS2BankVoice(CSoundObject& so, float master);
void PS2BankCommit();
void PS2BankForget(CSoundObject* so);
void PS2BankStop();
void PS2BankReport();

struct PS2TickCosts {
  unsigned network, mixer, available, write, voices, calls, decode, read;
};
extern PS2TickCosts ps2TickCosts;
extern bool ps2InsideTick;
struct PS2TickScope {
  unsigned& dst;
  unsigned long long start;
  explicit PS2TickScope(unsigned& value);
  ~PS2TickScope();
};
