#include <Engine/StdH.h>
#include <Engine/Base/ErrorReporting.h>
#include <Engine/Base/FileName.h>
#include <Engine/Base/Stream.h>
#include <Engine/Sound/SoundDecoder.h>

BOOL _bAMP11Enabled = FALSE;
BOOL _bOVEnabled = FALSE;

void CSoundDecoder::InitPlugins() {}
void CSoundDecoder::EndPlugins() {}

CSoundDecoder::CSoundDecoder(const CTFileName& path) : sdc_pmpeg(nullptr), sdc_pogg(nullptr)
{
  CTFileName expanded;
  if (ExpandFilePath(EFP_READ, path, expanded) == EFP_NONE) {
    ThrowF_t("File '%s' does not exist", static_cast<const char*>(path));
  }
}

CSoundDecoder::~CSoundDecoder() = default;
void CSoundDecoder::Clear() {}
BOOL CSoundDecoder::IsOpen() { return FALSE; }
void CSoundDecoder::GetFormat(WAVEFORMATEX& format) { format = {}; }
INDEX CSoundDecoder::Decode(void*, INDEX) { return 0; }
void CSoundDecoder::Reset() {}
