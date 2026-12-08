#pragma once

class PS2AudioOutput {
public:
  PS2AudioOutput(const char* module, int frequency, int channels);
  ~PS2AudioOutput();

  PS2AudioOutput(const PS2AudioOutput&) = delete;
  PS2AudioOutput& operator=(const PS2AudioOutput&) = delete;

  bool SetFormat(int frequency, int channels);
  unsigned Writable() const;
  bool Write(const void* samples, unsigned bytes);
  void Stop();
  void Play(const void* samples, unsigned bytes);
  void Flush();

private:
  unsigned frameBytes = 0;
  unsigned chunkBytes = 0;
};
