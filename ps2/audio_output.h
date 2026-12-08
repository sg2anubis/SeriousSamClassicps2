#pragma once

class PS2AudioOutput {
public:
  PS2AudioOutput(const char* module, int frequency, int channels);
  ~PS2AudioOutput();

  PS2AudioOutput(const PS2AudioOutput&) = delete;
  PS2AudioOutput& operator=(const PS2AudioOutput&) = delete;

  void Play(const void* samples, unsigned bytes);
  void Flush();

private:
  unsigned frameBytes;
  unsigned chunkBytes;
};
