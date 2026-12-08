#include "audio_output.h"

#include <audsrv.h>
#include <loadfile.h>

#include <algorithm>
#include <vector>

PS2AudioOutput::PS2AudioOutput(const char* module, int frequency, int channels)
  : frameBytes(static_cast<unsigned>(2 * channels)),
    chunkBytes(static_cast<unsigned>(frequency / 50) * frameBytes)
{
  if (SifLoadModule("rom0:LIBSD", 0, nullptr) < 0) throw "could not load LIBSD";
  if (SifLoadModule(module, 0, nullptr) < 0) throw "could not load audsrv.irx";
  if (audsrv_init() != AUDSRV_ERR_NOERROR) throw "could not initialize audsrv";
  audsrv_fmt_t format{frequency, 16, channels};
  if (audsrv_set_format(&format) != AUDSRV_ERR_NOERROR
      || audsrv_set_volume(MAX_VOLUME) != AUDSRV_ERR_NOERROR) {
    audsrv_quit();
    throw "could not configure the PS2 PCM output";
  }
}

PS2AudioOutput::~PS2AudioOutput()
{
  audsrv_quit();
}

void PS2AudioOutput::Play(const void* samples, unsigned bytes)
{
  const auto* pcm = static_cast<const char*>(samples);
  if (!frameBytes || !chunkBytes || bytes % frameBytes) throw "partial PCM sample frame";
  // audsrv starts the consumer with the first write. Keep the first write
  // below the capacity available before that consumer starts.
  while (bytes != 0) {
    const int chunk = std::min(bytes, chunkBytes);
    if (audsrv_wait_audio(chunk) != AUDSRV_ERR_NOERROR || audsrv_play_audio(pcm, chunk) != chunk) {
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
