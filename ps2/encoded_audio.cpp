#include <Engine/StdH.h>
#include "spu_effects.h"
#include "music_stream.h"
void TraceRoom(const char*, ...);
#include <Engine/Base/Console.h>
#include <Engine/Base/ErrorReporting.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/Stream.h>
#include <Engine/Sound/SoundDecoder.h>

#ifdef PS2_VORBIS
#include <vorbis/vorbisfile.h>
#include <algorithm>
#include <memory>

class CDecodeData_OGG {
public:
  PS2Music music;
  CTFileStream stream;
  OggVorbis_File vorbis{};
  WAVEFORMATEX format{};
  SLONG size = 0;
  bool open = false;

  ~CDecodeData_OGG()
  {
    if (open) ov_clear(&vorbis);
  }
};

namespace {

size_t ReadVorbis(void* output, size_t size, size_t count, void* source)
{
  PS2TickScope timerRead(ps2TickCosts.read);
  if (size == 0 || count == 0) return 0;
  auto& data = *static_cast<CDecodeData_OGG*>(source);
  try {
    const SLONG position = data.stream.GetPos_t();
    if (position < 0 || position >= data.size) return 0;
    const size_t blocks = std::min(count, static_cast<size_t>(data.size - position) / size);
    if (blocks != 0) data.stream.Read_t(output, static_cast<SLONG>(blocks * size));
    return blocks;
  } catch (const char*) {
    return 0;
  }
}

int SeekVorbis(void* source, ogg_int64_t offset, int direction)
{
  auto& data = *static_cast<CDecodeData_OGG*>(source);
  try {
    SLONG base;
    if (direction == SEEK_SET) base = 0;
    else if (direction == SEEK_CUR) base = data.stream.GetPos_t();
    else if (direction == SEEK_END) base = data.size;
    else return -1;
    if (base < 0 || base > data.size || offset < -base || offset > data.size - base) return -1;
    const SLONG position = base + static_cast<SLONG>(offset);
    data.stream.Seek_t(position, CTStream::SD_BEG);
    return data.stream.GetPos_t() == position ? 0 : -1;
  } catch (const char*) {
    return -1;
  }
}

long TellVorbis(void* source)
{
  auto& data = *static_cast<CDecodeData_OGG*>(source);
  try {
    return data.stream.GetPos_t();
  } catch (const char*) {
    return -1;
  }
}

const ov_callbacks VorbisCallbacks{ReadVorbis, SeekVorbis, nullptr, TellVorbis};

} // namespace
#endif

BOOL _bAMP11Enabled = FALSE;
BOOL _bOVEnabled = FALSE;

void CSoundDecoder::InitPlugins()
{
#ifdef PS2_VORBIS
  _bOVEnabled = TRUE;
#endif
}

void CSoundDecoder::EndPlugins()
{
  _bOVEnabled = FALSE;
}

CSoundDecoder::CSoundDecoder(const CTFileName& path) : sdc_pmpeg(nullptr), sdc_pogg(nullptr)
{
  CTFileName expanded;
  if (ExpandFilePath(EFP_READ, path, expanded) == EFP_NONE) {
    ThrowF_t("File '%s' does not exist", static_cast<const char*>(path));
  }
#ifdef PS2_VORBIS
  if (expanded.FileExt() != ".ogg") return;
  auto data = std::make_unique<CDecodeData_OGG>();
  try {
    const bool packed=data->music.Open(expanded,_fnmApplicationPath);
    TraceRoom("SSPS2 TRACK: %s %.75s -> %.85s", packed ? "IMA" : "VORBIS",
              static_cast<const char*>(path),static_cast<const char*>(expanded));
    if (packed) {
      auto& f=data->format;
      f.wFormatTag=WAVE_FORMAT_PCM;
      f.nChannels=2;
      f.nSamplesPerSec=data->music.rate;
      f.wBitsPerSample=16;
      f.nBlockAlign=4;
      f.nAvgBytesPerSec=4*f.nSamplesPerSec;
      sdc_pogg=data.release();
      return;
    }
    data->stream.Open_t(path);
    data->size = data->stream.GetStreamSize();
    if (data->size <= 0 || ov_open_callbacks(data.get(), &data->vorbis, nullptr, 0, VorbisCallbacks) != 0) {
      throw "invalid Vorbis stream";
    }
    data->open = true;
    const vorbis_info* info = ov_info(&data->vorbis, 0);
    if (!info || info->channels != 2 || info->rate <= 0 || info->rate > 48000) {
      throw "the mixer requires stereo Vorbis at up to 48 kHz";
    }
    data->format.wFormatTag = WAVE_FORMAT_PCM;
    data->format.nChannels = 2;
    data->format.nSamplesPerSec = info->rate;
    data->format.wBitsPerSample = 16;
    data->format.nBlockAlign = 4;
    data->format.nAvgBytesPerSec = info->rate * data->format.nBlockAlign;
    sdc_pogg = data.release();
  } catch (const char* error) {
    CPrintF("Cannot open encoded audio '%s': %s\n", static_cast<const char*>(path), error);
  }
#endif
}

CSoundDecoder::~CSoundDecoder()
{
  Clear();
}

void CSoundDecoder::Clear()
{
#ifdef PS2_VORBIS
  delete sdc_pogg;
#endif
  sdc_pogg = nullptr;
}

BOOL CSoundDecoder::IsOpen()
{
  return sdc_pogg != nullptr;
}

void CSoundDecoder::GetFormat(WAVEFORMATEX& format)
{
  format = {};
#ifdef PS2_VORBIS
  if (sdc_pogg) format = sdc_pogg->format;
#endif
}

INDEX CSoundDecoder::Decode(void* output, INDEX bytes)
{
#ifdef PS2_VORBIS
  if (!sdc_pogg || !output || bytes <= 0) return 0;
  const INDEX frameSize = sdc_pogg->format.nBlockAlign;
  bytes -= bytes % frameSize;
  PS2TickScope timerDecode(ps2TickCosts.decode);
  if (sdc_pogg->music.rate) return sdc_pogg->music.Decode(output,bytes);
  auto* pcm = static_cast<char*>(output);
  INDEX total = 0;
  while (total < bytes) {
    int section;
    const long read = ov_read(&sdc_pogg->vorbis, pcm + total, bytes - total, 0, 2, 1, &section);
    if (read <= 0) break;
    const vorbis_info* info = ov_info(&sdc_pogg->vorbis, section);
    if (!info || info->channels != sdc_pogg->format.nChannels
        || info->rate != sdc_pogg->format.nSamplesPerSec) break;
    total += read;
  }
  return total;
#else
  (void)output;
  (void)bytes;
  return 0;
#endif
}

void CSoundDecoder::Reset()
{
#ifdef PS2_VORBIS
  if (sdc_pogg && sdc_pogg->music.rate) { sdc_pogg->music.cursor=0; return; }
  if (sdc_pogg && ov_pcm_seek(&sdc_pogg->vorbis, 0) != 0) Clear();
#endif
}
