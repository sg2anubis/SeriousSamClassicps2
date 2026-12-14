#pragma once

class CSoundObject;

// Keep the loudest effects in stable order without allocating in the mixer.
struct PS2VoiceBudget {
  static constexpr unsigned Limit = 8;
  const CSoundObject* voices[Limit]{};
  float gains[Limit]{};
  unsigned candidates = 0;

  void Consider(const CSoundObject* voice, float gain) {
    if (!(gain > 0)) return;
    ++candidates;
    unsigned i = Limit;
    while (i && gain > gains[i - 1]) {
      if (i < Limit) {
        voices[i] = voices[i - 1];
        gains[i] = gains[i - 1];
      }
      --i;
    }
    if (i < Limit) {
      voices[i] = voice;
      gains[i] = gain;
    }
  }

  bool Selected(const CSoundObject* voice) const {
    for (auto* v : voices) if (v == voice) return true;
    return false;
  }
};

extern bool ps2LimitEffects;
extern unsigned ps2PeakEffects, ps2SkippedEffects, ps2LimitedMixes;
void AdvancePS2Effect(CSoundObject& voice);
