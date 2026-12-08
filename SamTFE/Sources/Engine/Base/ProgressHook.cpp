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

#include <Engine/StdH.h>
#include <Engine/Base/CTString.h>
#include <Engine/Base/ProgressHook.h>
#include <Engine/Network/Network.h>
#include <Engine/Network/CommunicationInterface.h>
#ifdef PLATFORM_DREAMCAST
#include <Engine/Base/Dreamcast/DCVmu.h>
extern "C" int dc_bVerboseLog;  // DCPosix.cpp: "verbose" in DCOPTS.TXT
#endif

static void (*_pLoadingHook_t)(CProgressHookInfo *pgli) = NULL;  // hook for loading/connecting
static CProgressHookInfo _phiLoadingInfo; // info passed to the hook
BOOL _bRunNetUpdates = FALSE;
static CTimerValue tvLastUpdate;
static BOOL  bTimeInitialized = FALSE;
extern FLOAT net_fSendRetryWait;

#ifdef PLATFORM_DREAMCAST
// print loading progress and memory use to the serial console, so a slow load
// can be told apart from a hang and we can see where the 16 MB goes.
// Kept to plain C on purpose: no heap calls, no C++ statics.
extern "C" int dbgio_printf(const char *fmt, ...);
extern "C" void *mm_sbrk(unsigned long increment);
extern "C" void DCGL_TextureMemoryKB(int *piFree, int *piUsed);  // DCGLBridge.c
#ifdef DC_MEMGUARD
extern "C" void DCHeapCheck(const char *strWhere, uint32_t ulCaller);
#else
#define DCHeapCheck(a, b) ((void)0)
#endif
static void DCLogProgress(FLOAT fCompleted)
{
  static char acLast[64] = "";
  static int iLastStep = -1;
  const char *strDesc = (const char *)_phiLoadingInfo.phi_strDescription;
  if (strDesc==NULL) strDesc = "";
  int iStep = dc_bVerboseLog ? (int)(fCompleted*20.0f)   // every 5%
                             : (int)(fCompleted*4.0f);   // every 25%
  if (iStep==iLastStep && strncmp(acLast, strDesc, sizeof(acLast)-1)==0) return;
  iLastStep = iStep;
  strncpy(acLast, strDesc, sizeof(acLast)-1);
  acLast[sizeof(acLast)-1] = 0;
  // the heap grows upward to the 16 MB end of RAM (0x8d000000); its top
  // never moves back down, so this is the high-water mark
  unsigned long ulTop = (unsigned long)mm_sbrk(0);
  int iVramFree, iVramUsed;
  DCGL_TextureMemoryKB(&iVramFree, &iVramUsed);
  // measured against 16 MB even on a 32 MB console: a negative number is how
  // far over a stock Dreamcast the game is
  long slLeft16 = ((long)0x8d000000L - (long)ulTop) / 1024;
  dbgio_printf("SSDC: loading '%s' %d%%  (RAM: %ld KB left of 16 MB%s; video RAM for textures: %d KB used, %d KB left)\n",
    acLast, (int)(fCompleted*100.0f), slLeft16, slLeft16 < 0 ? " - OVER" : "", iVramUsed, iVramFree);
}
#endif

// set hook for loading/connecting
void SetProgressHook(void (*pHook)(CProgressHookInfo *pgli))
{
  _pLoadingHook_t = pHook;
}
// call loading/connecting hook
void SetProgressDescription(const CTString &strDescription)
{
  _phiLoadingInfo.phi_strDescription = strDescription;
}

void CallProgressHook_t(FLOAT fCompleted)
{
#ifdef PLATFORM_DREAMCAST
  // bare-bones trace of the first calls, to find where a crash happens
  static int ctCalls = 0;
  BOOL bTrace = ctCalls<3;
  ctCalls++;
  if (bTrace) dbgio_printf("SSDC: progress hook call %d (%d/1000)\n", ctCalls, (int)(fCompleted*1000.0f));
  DCHeapCheck("progress hook, before drawing", ctCalls);
#endif
  if (_pLoadingHook_t!=NULL) {
    _phiLoadingInfo.phi_fCompleted = fCompleted;
    _pLoadingHook_t(&_phiLoadingInfo);
#ifdef PLATFORM_DREAMCAST
    if (bTrace) dbgio_printf("SSDC: progress hook drawn\n");
    DCHeapCheck("progress hook, after drawing", ctCalls);
    DCLogProgress(fCompleted);
    DCVmu_Loading(fCompleted);   // progress bar on the VMU screens
#endif

 
#ifndef PS2_ROOM_VIEWER
    if (!bTimeInitialized) {
      tvLastUpdate = _pTimer->GetHighPrecisionTimer();
      bTimeInitialized = TRUE;
    }
    CTimerValue tvNow = _pTimer->GetHighPrecisionTimer();
    if ((tvNow-tvLastUpdate) > CTimerValue(net_fSendRetryWait*1.1f)) {
		  if (_pNetwork->ga_IsServer) {
        // handle server messages
        _cmiComm.Server_Update();
		  } else {
			  // handle client messages
			  _cmiComm.Client_Update();
		  }
      tvLastUpdate = _pTimer->GetHighPrecisionTimer();
    }
#endif

  }
}

