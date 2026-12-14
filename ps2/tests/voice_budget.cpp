#include "../../SamTFE/Sources/Engine/Sound/PS2VoiceBudget.h"
#include <cassert>
class CSoundObject {};

int main()
{
  CSoundObject voices[12];
  PS2VoiceBudget budget;
  for (int i = 0; i < 12; ++i) budget.Consider(&voices[i], float(i));
  assert(budget.candidates == 11);
  for (int i = 0; i < 12; ++i) assert(budget.Selected(&voices[i]) == (i >= 4));
  PS2VoiceBudget tied;
  for (auto& v : voices) tied.Consider(&v, 0.5f);
  for (int i = 0; i < 12; ++i) assert(tied.Selected(&voices[i]) == (i < 8));
}
