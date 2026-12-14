/* Copyright (c) 2002-2012 Croteam Ltd. 
This program is free software; you can redistribute it and/or modify
it under the terms of version 2 of the GNU General Public License as published by
the Free Software Foundation


This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA. */

#include "Engine/StdH.h"
#if defined(PLATFORM_PS2) && defined(PS2_RUNTIME_UI)
#include "spu_effects.h"
#endif

#include <Engine/Sound/SoundData.h>
#include <Engine/Base/Console.h>

#include <Engine/Base/Memory.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Sound/Wave.h>
#include <Engine/Sound/SoundDecoder.h>
#include <Engine/Sound/SoundLibrary.h>
#include <Engine/Sound/SoundObject.h>

#include <Engine/Templates/Stock_CSoundData.h>

#if defined(PLATFORM_PS2) && defined(PS2_RUNTIME_UI)
#include <Engine/Base/Timer.h>
#include "PS2VoiceBudget.h"
#include <sio.h>
#endif

/* ====================================================
 *
 *  Sound data awareness functions
 */

/*
 *  Pause all playing
 */
void CSoundData::PausePlayingObjects(void)
{
  // for all objects linked to data pause playing
  FOREACHINLIST(CSoundObject, so_Node, sd_ClhLinkList, itCsoPause) {
    // pause playing
    itCsoPause->Pause();
  }
}

/*
 *  For all objects resume play
 */
void CSoundData::ResumePlayingObjects(void)
{
  // for all objects resume play
  FOREACHINLIST(CSoundObject, so_Node, sd_ClhLinkList, itCsoResume) {
    // call play method again
    itCsoResume->Resume();
  }
}


/*
 *  Add object in sound aware list
 */
void CSoundData::AddObjectLink(CSoundObject &CsoAdd)
{
  // add object to list tail
  sd_ClhLinkList.AddTail(CsoAdd.so_Node);
}

/*
 *  Remove a object from aware list
 */
void CSoundData::RemoveObjectLink(CSoundObject &CsoRemove)
{
  // remove it from list
  CsoRemove.so_Node.Remove();
}


/* ====================================================
 *
 *  Class global methods
 */

// Constructor
CSoundData::CSoundData()
{
  sd_pswBuffer = NULL;
#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
  memset(&sd_dcSample, 0, sizeof(sd_dcSample));
#endif
}

// Destructor
CSoundData::~CSoundData()
{
  Clear();
}


#ifdef PLATFORM_DREAMCAST
// main RAM used by sound samples, for the memory report (DCGLBridge.c)
extern "C" { long dc_slSoundBytes = 0; }
#endif
#ifdef PLATFORM_PS2
static constexpr SLONG PS2PCMCacheBudget = 1536 * 1024;
static SLONG ps2PCMCacheBytes = 0;
#endif
#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
void DCVoices_ReleaseData(CSoundData *psd);   // Dreamcast/DCVoices.cpp
extern "C" int dc_bOptStreamAica;
extern "C" int dc_bVerboseLog;
extern "C" int dbgio_printf(const char *, ...);
static INDEX _ctDCSpuFull = 0;
#endif

// Free Buffer (and all linked Objects)
void CSoundData::ClearBuffer(void)
{
#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
  // nothing may keep playing it, then give its sound RAM back
  if (sd_dcSample.spu != 0) {
    DCVoices_ReleaseData(this);
    DCAica_Free(&sd_dcSample);
  }
#endif
  ClearBufferPCM_DC();
}

// free the 16-bit copy in main RAM
void CSoundData::ClearBufferPCM_DC(void)
{
  // if buffer exist
  if( sd_pswBuffer!=NULL) {
#ifdef PLATFORM_DREAMCAST
    dc_slSoundBytes -= (long)(sd_slBufferSampleSize * sd_wfeFormat.nChannels * 2 + 8);
#endif
#ifdef PLATFORM_PS2
    ps2PCMCacheBytes -= sd_slPS2PCMBytes;
    sd_slPS2PCMBytes = 0;
#endif
    // release it
    FreeMemory( sd_pswBuffer);
    sd_pswBuffer = NULL;
  }
}


// Get Sound Length in seconds
double CSoundData::GetSecondsLength(void)
{
  // if not encoded
  if (!(sd_ulFlags&SDF_ENCODED) ) {
    // len is read from wave
    return sd_dSecondsLength;
  // if encoded
  } else {
    // implement this!!!!
    ASSERT(FALSE);
    return 0;
  }
}


/* ====================================================
 *
 *  Input methods (load sound in SoundData class)
 */

#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
// A WAV whose sound data was replaced by ADPCM when the disc was made
// (dreamcast/adpcm_sounds.py): the original RIFF header, so lengths and
// format come out as before, then "SSDCADP1", the sample count, rate and
// ADPCM byte count (little-endian 32-bit), then the ADPCM bytes. Reading
// a quarter of the bytes and not encoding saves load time.
static BOOL DCReadEncodedSound_t(CTStream *inFile, DCAicaSample &sample, int &iUpload)
{
  static const char achMagic[8] = { 'S','S','D','C','A','D','P','1' };
  const SLONG slPos = inFile->GetPos_t();
  if (inFile->GetStreamSize() - slPos < 20) return FALSE;
  char ach[8];
  inFile->Read_t(ach, sizeof(ach));
  if (memcmp(ach, achMagic, sizeof(ach)) != 0) {
    inFile->SetPos_t(slPos);
    return FALSE;
  }
  ULONG ulSamples, ulRate, ulBytes;
  (*inFile) >> ulSamples >> ulRate >> ulBytes;
  DCAicaUpload upload;
  if (DCAica_BeginEncoded(&upload, ulSamples, ulRate, ulBytes) != 0) {
    iUpload = -1;   // sound RAM full (reported by the caller) or a bad file
    return TRUE;
  }
  try {
    for (ULONG ulDone = 0; ulDone < ulBytes; ) {
      const ULONG ulPart = Min(ulBytes - ulDone, (ULONG)sizeof(upload.block));
      inFile->Read_t(upload.block, ulPart);
      DCAica_AppendEncoded(&upload, ulPart);
      ulDone += ulPart;
    }
  } catch (...) {
    DCAica_AbortUpload(&upload);
    throw;
  }
  iUpload = DCAica_FinishEncoded(&upload, &sample);
  return TRUE;
}
#endif

#ifdef PLATFORM_PS2
SLONG CSoundData::ReleaseIdlePS2PCM(void)
{
  if (!_pSound || !ps2PCMCacheBytes) return 0;
  const SLONG bytesBefore = ps2PCMCacheBytes;
  // Playback and game I/O run on the EE thread. A linked voice may still
  // need its PCM, including a paused voice awaiting the next mix.
#ifdef PS2_RUNTIME_UI
  // Give the allocator a retry after releasing large idle samples. Avoid
  // flushing all the small combat sounds on the first renderer allocation.
  if (ps2LimitEffects) {
    FOREACHINLIST(CSoundData, sd_Node, _pSound->sl_ClhAwareList, sound) {
      if (sound->sd_slPS2PCMBytes >= 65536 && sound->sd_ClhLinkList.IsEmpty()) sound->ClearBuffer();
    }
    if (bytesBefore != ps2PCMCacheBytes) return bytesBefore - ps2PCMCacheBytes;
  }
#endif
  FOREACHINLIST(CSoundData, sd_Node, _pSound->sl_ClhAwareList, sound) {
    if (sound->sd_ClhLinkList.IsEmpty()) sound->ClearBuffer();
  }
  return bytesBefore - ps2PCMCacheBytes;
}

SLONG CSoundData::CachedPS2PCMBytes() { return ps2PCMCacheBytes; }

BOOL CSoundData::LoadPS2PCM(bool optionalPrewarm)
{
  if (sd_pswBuffer) return TRUE;
  if (!_pSound->IsActive()) return FALSE;

#ifdef PS2_RUNTIME_UI
  if ((sd_ulFlags & PS2Resident) || PS2BankAttach(*this)) return TRUE;
  const auto loadStart = _pTimer->GetHighPrecisionTimer();
#endif
  SWORD *buffer = nullptr;
  try {
    CTFileStream stream;
    stream.Open_t(GetName());
    PCMWaveInput wave;
    WAVEFORMATEX format = wave.LoadInfo_t(&stream);
    ULONG pcmRate = _pSound->sl_SwfeFormat.nSamplesPerSec;
    constexpr char thunderDirectory[] = "Sounds/Environment/Thunders/";
    const auto* name = static_cast<const char*>(GetName());
    if (stricmp(name, "Sounds/Environment/rain.wav") == 0
        || stricmp(name, "Sounds/Environment/wind.wav") == 0
        || strnicmp(name, thunderDirectory, sizeof(thunderDirectory) - 1) == 0) {
      // Leave PCM cache room for short combat sounds during the storm.
      pcmRate = Min(pcmRate, 11025UL);
    }
    format.nSamplesPerSec = Min(format.nSamplesPerSec, pcmRate);
    format.wBitsPerSample = 16;
    const ULONG pcmBytes = wave.DetermineBufferSize(format);
    if (pcmBytes < sizeof(ULONG) || pcmBytes > PS2PCMCacheBudget - 8) return FALSE;
    const SLONG allocation = static_cast<SLONG>(pcmBytes + 8);
    // Extra startup sounds must not evict the opening set. Leave room
    // for other voices when entering the level.
    if (optionalPrewarm && ps2PCMCacheBytes + allocation > PS2PCMCacheBudget - 128 * 1024) return FALSE;
    if (ps2PCMCacheBytes + allocation > PS2PCMCacheBudget) {
      FOREACHINLIST(CSoundData, sd_Node, _pSound->sl_ClhAwareList, sound) {
        if (sound->sd_ClhLinkList.IsEmpty()) sound->ClearBuffer();
        if (ps2PCMCacheBytes + allocation <= PS2PCMCacheBudget) break;
      }
      if (ps2PCMCacheBytes + allocation > PS2PCMCacheBudget) return FALSE;
    }

    buffer = static_cast<SWORD*>(malloc(allocation));
    if (!buffer) return FALSE;
    wave.LoadData_t(&stream, buffer, format);
    const SLONG samples = wave.GetDataLength(format);
    memcpy(reinterpret_cast<UBYTE*>(buffer) + samples * format.nChannels * sizeof(SWORD),
           buffer, sizeof(ULONG));

    sd_wfeFormat = format;
    sd_slBufferSampleSize = samples;
    sd_pswBuffer = buffer;
    sd_slPS2PCMBytes = allocation;
    ps2PCMCacheBytes += allocation;
#ifdef PS2_RUNTIME_UI
    const double millis = (_pTimer->GetHighPrecisionTimer() - loadStart).GetSeconds() * 1000.0;
    if (millis >= 5) {
      char line[224];
      std::snprintf(line, sizeof(line), "SSPS2 PCM LOAD: %u ms, %lu bytes, %s",
                    static_cast<unsigned>(millis), static_cast<unsigned long>(pcmBytes),
                    static_cast<const char*>(GetName()));
      sio_puts(line);
    }
#endif
    return TRUE;
  } catch (const char* error) {
    if (buffer) FreeMemory(buffer);
    CPrintF("Cannot load PCM '%s': %s\n", static_cast<const char*>(GetName()), error);
    return FALSE;
  }
}
#endif

// Read sound in memory
void CSoundData::Read_t(CTStream *inFile)  // throw char *
{
  // synchronize access to sounds
  CTSingleLock slSounds(&_pSound->sl_csSound, TRUE);

  ASSERT( sd_pswBuffer==NULL);
  sd_ulFlags = NONE;

  // get filename
  CTFileName fnm = inFile->GetDescription();
  // if this is encoded file
  if (fnm.FileExt()==".ogg" || fnm.FileExt()==".mp3") {
    CSoundDecoder *pmpd = new CSoundDecoder(fnm);
    if (pmpd->IsOpen()) {
      pmpd->GetFormat(sd_wfeFormat);
    }
    delete pmpd;
    // mark that this is streaming encoded file
    sd_ulFlags = SDF_ENCODED|SDF_STREAMING;

  // if this is wave file
  } else {
    // load wave info
    PCMWaveInput CpwiLoad;
    sd_wfeFormat = CpwiLoad.LoadInfo_t(inFile);
    // store sample length in seconds and average byte rate
    sd_dSecondsLength = CpwiLoad.GetSecondsLength();

#ifndef PLATFORM_PS2
    // if sound library is in lower format convert sound to library format
    if ((_pSound->sl_SwfeFormat).nSamplesPerSec < sd_wfeFormat.nSamplesPerSec) {
      sd_wfeFormat.nSamplesPerSec = (_pSound->sl_SwfeFormat).nSamplesPerSec;
    }
    // same goes for bits/sample (must be 16)
    sd_wfeFormat.wBitsPerSample = 16;

    // if library is active create buffer and load sound data
    if (_pSound->IsActive()) {
      sd_slBufferSampleSize = CpwiLoad.GetDataLength(sd_wfeFormat);
#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
      int iUpload = -1;
      if (DCReadEncodedSound_t(inFile, sd_dcSample, iUpload)) {
        // already ADPCM on the disc: copied straight to sound RAM
      } else if (dc_bOptStreamAica) {
        DCAicaUpload upload;
        if (DCAica_BeginUpload(&upload, sd_slBufferSampleSize, sd_wfeFormat.nChannels,
                               sd_wfeFormat.nSamplesPerSec) == 0) {
          try {
            CpwiLoad.LoadDataToSink_t(inFile, sd_wfeFormat, DCAica_AppendSample, &upload);
            iUpload = DCAica_FinishUpload(&upload, &sd_dcSample);
            const ULONG ulPcmBytes = CpwiLoad.DetermineBufferSize(sd_wfeFormat);
            if (iUpload == 0 && dc_bVerboseLog && ulPcmBytes >= 128 * 1024) {
              dbgio_printf("SSDC: streamed WAV %s: %lu B PCM through %lu B of upload state\n",
                           (const char *)fnm, (unsigned long)ulPcmBytes, (unsigned long)sizeof(upload));
            }
          } catch (...) {
            DCAica_AbortUpload(&upload);
            throw;
          }
        }
      } else
#endif
      {
        SLONG slBufferSize = CpwiLoad.DetermineBufferSize(sd_wfeFormat);
        sd_pswBuffer = (SWORD*)AllocMemory(slBufferSize + 8);
#ifdef PLATFORM_DREAMCAST
        dc_slSoundBytes += (long)(sd_slBufferSampleSize * sd_wfeFormat.nChannels * 2 + 8);
#endif
        CpwiLoad.LoadData_t(inFile, sd_pswBuffer, sd_wfeFormat);
        // Append the first sample for the software mixer's interpolation.
        // (byte copy: slBufferSize can be 2 mod 4, and a real SH-4 faults on
        // a misaligned 4-byte write)
        memcpy(((UBYTE*)sd_pswBuffer) + slBufferSize, sd_pswBuffer, sizeof(ULONG));
#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
        iUpload = DCAica_Upload(&sd_dcSample, sd_pswBuffer, sd_slBufferSampleSize,
                                sd_wfeFormat.nChannels, sd_wfeFormat.nSamplesPerSec);
        ClearBufferPCM_DC();
#endif
      }
#if defined(PLATFORM_DREAMCAST) && defined(DC_HW_SOUND)
      if (iUpload != 0) {
        if (_ctDCSpuFull++ < 10) {
          CPrintF("SSDC: sound RAM full - '%s' (%d KB) won't play\n",
                  (const char *) fnm, (int)(sd_slBufferSampleSize * sd_wfeFormat.nChannels * 2 / 1024));
        }
      }
#endif
    }
#endif
  }

  // add to sound aware list
  _pSound->AddSoundAware(*this);
}


// Sound can't be written to file
void CSoundData::Write_t( CTStream *outFile)
{
  ASSERTALWAYS("Cannot write sounds!");
  throw TRANS("Cannot write sounds!");
}

/* Get the description of this object. */
CTString CSoundData::GetDescription(void)
{
  CTString str;
  str.PrintF("%dkHz %dbit %s %.2lfs",
    sd_wfeFormat.nSamplesPerSec/1000,
    sd_wfeFormat.wBitsPerSample,
    sd_wfeFormat.nChannels==1 ? "mono" : "stereo",
    sd_dSecondsLength);
  return str;
}


/* ====================================================
 *
 *  Class CLEAR method
 */

// Free memory allocated for sound and Release DXBuffer
void CSoundData::Clear(void)
{
  // synchronize access to sounds
  CTSingleLock slSounds(&_pSound->sl_csSound, TRUE);

  // clear BASE class
  CSerial::Clear();

  // free DXBuffer
  ClearBuffer();

  // if added as sound aware, remove it from sound aware list
  if(IsHooked()) {
    _pSound->RemoveSoundAware(*this);
  }
}


// check if this kind of objects is auto-freed
BOOL CSoundData::IsAutoFreed(void)
{
  return FALSE;
}


// get amount of memory used by this object
SLONG CSoundData::GetUsedMemory(void)
{
  SLONG slUsed = sizeof(*this);
  if( sd_pswBuffer!=NULL) {
    ASSERT( sd_wfeFormat.nChannels==1 || sd_wfeFormat.nChannels==2);
    slUsed += sd_slBufferSampleSize * sd_wfeFormat.nChannels *2; // all sounds are 16-bit
  }
  return slUsed;
}


/* ====================================================
 *
 *  Reference counting functions
 */

// Add one reference
void CSoundData::AddReference(void)
{
  ASSERT(this!=NULL);
  MarkUsed();
}


// Remove one reference
void CSoundData::RemReference(void)
{
  ASSERT(this!=NULL);
  _pSoundStock->Release(this);
}
