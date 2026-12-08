#include "audio_output.h"

#include <audsrv.h>
#include <loadfile.h>

#include <algorithm>
#include <vector>

PS2AudioOutput::PS2AudioOutput(const char* module, int frequency, int channels)
{
  if (SifLoadModule("rom0:LIBSD", 0, nullptr) < 0) throw "could not load LIBSD";
  if (SifLoadModule(module, 0, nullptr) < 0) throw "could not load audsrv.irx";
  if (audsrv_init() != AUDSRV_ERR_NOERROR) throw "could not initialize audsrv";
  if (!SetFormat(frequency, channels)) {
    audsrv_quit();
    throw "could not configure the PS2 PCM output";
  }
}

PS2AudioOutput::~PS2AudioOutput()
{
  audsrv_quit();
}

bool PS2AudioOutput::SetFormat(int frequency, int channels)
{
  if (frequency < 50 || (channels != 1 && channels != 2)) return false;
  Stop();
  audsrv_fmt_t format{frequency, 16, channels};
  if (audsrv_set_format(&format) != AUDSRV_ERR_NOERROR
      || audsrv_set_volume(MAX_VOLUME) != AUDSRV_ERR_NOERROR) return false;
  frameBytes = 2 * channels;
  chunkBytes = (frequency / 50) * frameBytes;
  return true;
}

unsigned PS2AudioOutput::Writable() const
{
  const int available = audsrv_available();
  return (available > 0 && frameBytes) ? available - available % frameBytes : 0;
}

bool PS2AudioOutput::Write(const void* samples, unsigned bytes)
{
  if (!frameBytes || bytes % frameBytes) return false;
  return audsrv_play_audio(static_cast<const char*>(samples), bytes) == static_cast<int>(bytes);
}

void PS2AudioOutput::Stop()
{
  audsrv_stop_audio();
}

void PS2AudioOutput::Play(const void* samples, unsigned bytes)
{
  const auto* pcm = static_cast<const char*>(samples);
  if (!frameBytes || !chunkBytes || bytes % frameBytes) throw "partial PCM sample frame";
  // audsrv starts the consumer with the first write. Keep the first write
  // below the capacity available before that consumer starts.
  while (bytes != 0) {
    const int chunk = std::min(bytes, chunkBytes);
    if (audsrv_wait_audio(chunk) != AUDSRV_ERR_NOERROR || !Write(pcm, chunk)) {
      throw "could not submit the complete PCM chunk to audsrv";
    }
    pcm += chunk;
    bytes -= chunk;
  }
}

void PS2AudioOutput::Flush()
{
  // Submit enough silence to carry the last PCM samples past the ring's
  // read cursor before quitting. The ring keeps running until stopped.
  const std::vector<char> silence(chunkBytes);
  for (int i = 0; i < 8; ++i) Play(silence.data(), silence.size());
}
