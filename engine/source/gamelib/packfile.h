/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) 2004 - 2014 OpenBOR Team
 */

#ifndef SPK_SUPPORTED

#ifndef PACKFILE_H
#define PACKFILE_H

#include <stdio.h>

#include "globals.h"

#ifndef WIN
#include <unistd.h>
#define O_BINARY 0
#endif

#ifdef SDL
#include <SDL.h>
#endif

#ifdef PSP
#include "image.h"
#endif

#ifdef VITA
#include "libvita2d/include/vita2d.h"
#include "types.h"
#endif

#define ALIGN(x, a) (((x) + ((a)-1)) & ~((a)-1))
#define CDSECTOR_SIZE 2048u

#define PACKFILE_PATH_MAX 512 // Maximum length of file path string.
#define MAX_TRACKS 256        // Maximum number of BGM Tracks. IMPORTANT: Wii max number is 256 (maybe for low memory??)

typedef struct pnamestruct
{
    uint32_t pns_len;               // Length of the struct in bytes
    uint32_t filestart;             // Start position of referenced file
    uint32_t filesize;              // Size of referenced file
    char namebuf[MAX_FILENAME_LEN]; // Buffer to hold the file's name
} pnamestruct;

typedef struct fileliststruct
{
    char filename[MAX_FILENAME_LEN];
    int nTracks;
    char bgmFileName[MAX_TRACKS][MAX_FILENAME_LEN];
    int bgmTrack;
    unsigned int bgmTracks[MAX_TRACKS];
#if PSP
    Image *preview;
#elif VITA
    vita2d_texture *preview;
#else
    s_screen *preview;
#endif
} fileliststruct;

// All of these return -1 on error
int pak_is_supported(const char *filename);
void pak_set_mode(int mode);
int pak_init();
void pak_term();

#define pak_test(filename, pakfilename) pak_close(pak_open(filename, pakfilename))
#define pak_tell(handle) pak_seek(handle, 0, SEEK_CUR)
int pak_open(const char *filename, const char *pakfilename);
int pak_close(int handle);
int pak_seek(int handle, long long offset, int whence);
int pak_read(int handle, void *buf, int len);
int pak_eof(int fd);

void pak_music_read(fileliststruct *filelist, int dListTotal);
int pak_music_play(fileliststruct *filelist, int bgmLoop, int curPos, int scrPos);

#endif

#endif
