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

/* rcg10142001 Implemented. */


// !!! FIXME: rcg10142001 This should really be using CTStrings...


#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <sys/types.h>
#include <dirent.h>
#include <sys/param.h>
#include <unistd.h>

#include <Engine/Engine.h>
#include <Engine/Base/FileSystem.h>

#if defined(PLATFORM_PS2)
#include "DataPath.h"
#elif !defined(PLATFORM_DREAMCAST)
#include "SDL.h"
#endif

ENGINE_API CFileSystem *_pFileSystem = NULL;


class CUnixFileSystem : public CFileSystem
{
public:
    CUnixFileSystem(const char *argv0, const char *gamename);
    virtual ~CUnixFileSystem(void);
    virtual void GetExecutablePath(char *buf, ULONG bufSize);
    virtual void GetUserDirectory(char *buf, ULONG bufSize);
    virtual CDynamicArray<CTString> *FindFiles(const char *dir,
                                               const char *wildcard);
protected:
#ifdef PLATFORM_PS2
    char exePath[MAX_PATH];
    char userDir[MAX_PATH];
#else
    char *exePath;
    char *userDir;
#endif
};

CFileSystem *CFileSystem::GetInstance(const char *argv0, const char *gamename)
{
    return(new CUnixFileSystem(argv0, gamename));
}


const char *CFileSystem::GetDirSeparator(void)
{
    return("/");
}


BOOL CFileSystem::IsDummyFile(const char *fname)
{
    return( (strcmp(fname, ".") == 0) || (strcmp(fname, "..") == 0) );
}


BOOL CFileSystem::Exists(const char *fname)
{
    struct stat s;
    if (stat(fname, &s) == -1)
        return(FALSE);

    return(TRUE);
}


BOOL CFileSystem::IsDirectory(const char *fname)
{
    struct stat s;
    if (stat(fname, &s) == -1){
        #ifdef NDEBUG
        //CPrintF(TRANSV("Debug: CFileSystem::IsDirectory error'%s' : \n"), (const char *)fname);
        #endif //_DEBUG
        return(FALSE);
    }
    #ifdef NDEBUG
	/*CPrintF(TRANSV("Debug: '%s' : "), (const char *)fname);
    switch (s.st_mode & S_IFMT) {
     case S_IFBLK:  CPrintF(TRANSV("block device\n"));            break;
     case S_IFCHR:  CPrintF(TRANSV("character device\n"));        break;
     case S_IFDIR:  CPrintF(TRANSV("directory\n"));               break;
     case S_IFIFO:  CPrintF(TRANSV("FIFO/pipe\n"));               break;
     case S_IFLNK:  CPrintF(TRANSV("symlink\n"));                 break;
     case S_IFREG:  CPrintF(TRANSV("regular file\n"));            break;
     case S_IFSOCK: CPrintF(TRANSV("socket\n"));                  break;
    default:        CPrintF(TRANSV("unknown?\n"));                break;
    }*/
    #endif //_DEBUG

    return(S_ISDIR(s.st_mode) ? TRUE : FALSE);
}


#ifdef PLATFORM_DREAMCAST
// Where the game data lives. The first root that has the main data archive
// wins:  /pc = dcload-ip/serial (PC folder, for development),
//        /sd = SD card adapter, /cd = the burned disc.
// The engine takes the folder *above* the executable's folder as the game
// root, so we report a fake "<root>Bin/SeriousSam" executable path.
static const char *_astrDataRoots[] = { "/pc/SSData/", "/sd/SSData/", "/cd/" };

static char *DCStrDup(const char *str)
{
    char *retval = (char *) malloc(strlen(str) + 1);
    strcpy(retval, str);
    return retval;
}

CUnixFileSystem::CUnixFileSystem(const char *argv0, const char *gamename)
{
    const char *strRoot = "/cd/";
    for (size_t i = 0; i < sizeof(_astrDataRoots) / sizeof(_astrDataRoots[0]); i++) {
        char strTest[MAX_PATH];
        snprintf(strTest, sizeof(strTest), "%s1_00c.gro", _astrDataRoots[i]);
        if (access(strTest, F_OK) == 0) {
            strRoot = _astrDataRoots[i];
            break;
        }
    }
    char strExe[MAX_PATH];
    snprintf(strExe, sizeof(strExe), "%sBin/", strRoot);
    exePath = DCStrDup(strExe);
    // the disc is read-only: logs, config and temp files go to the RAM disk
    // (saving to the VMU comes later)
    userDir = DCStrDup("/ram/");
    printf("Dreamcast file system: data in %s, user files in %s\n", strRoot, userDir);
}

CUnixFileSystem::~CUnixFileSystem(void)
{
    free(userDir);
    free(exePath);
}

void CUnixFileSystem::GetExecutablePath(char *buf, ULONG bufSize)
{
    snprintf(buf, bufSize, "%sSeriousSam", exePath);
}

void CUnixFileSystem::GetUserDirectory(char *buf, ULONG bufSize)
{
    snprintf(buf, bufSize, "%s", userDir);
}

#elif defined(PLATFORM_PS2)

CUnixFileSystem::CUnixFileSystem(const char *argv0, const char *gamename)
{
    if (!PS2BuildDataPath(argv0, "", userDir, sizeof(userDir))) {
        snprintf(userDir, sizeof(userDir), "%s", "mass:/");
    }
    const char *executable = argv0 && *argv0 ? argv0 : "mass:/SeriousSam";
    snprintf(exePath, sizeof(exePath), "%s", executable);
}

CUnixFileSystem::~CUnixFileSystem() = default;

void CUnixFileSystem::GetExecutablePath(char *buf, ULONG bufSize)
{
    snprintf(buf, bufSize, "%s", exePath);
}

void CUnixFileSystem::GetUserDirectory(char *buf, ULONG bufSize)
{
    snprintf(buf, bufSize, "%s", userDir);
}

#else

CUnixFileSystem::CUnixFileSystem(const char *argv0, const char *gamename)
{
    exePath = SDL_GetBasePath();
    userDir = SDL_GetPrefPath("Serious-Engine", gamename);
}


CUnixFileSystem::~CUnixFileSystem(void)
{
    SDL_free(userDir);
    SDL_free(exePath);
}


void CUnixFileSystem::GetExecutablePath(char *buf, ULONG bufSize)
{
    SDL_snprintf(buf, bufSize, "%s", exePath);
}


void CUnixFileSystem::GetUserDirectory(char *buf, ULONG bufSize)
{
    SDL_snprintf(buf, bufSize, "%s", userDir);
}

#endif


CDynamicArray<CTString> *CUnixFileSystem::FindFiles(const char *dir,
                                                   const char *wildcard)
{
    CDynamicArray<CTString> *retval = new CDynamicArray<CTString>;
    DIR *d = opendir(dir);

    if (d != NULL)
    {
        struct dirent *dent;
        while ((dent = readdir(d)) != NULL)
        {
            CTString str(dent->d_name);
            if (str.Matches(wildcard))
                *retval->New() = str;
        }
        closedir(d);
    }

    return(retval);
}

// end of UnixFileSystem.cpp ...


