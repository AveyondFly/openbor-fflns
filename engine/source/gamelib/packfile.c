/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) 2004 - 2014 OpenBOR Team
 */

/*
    Code to read files from packfiles.

    ============= Format description (a bit cryptical) ================
v0
    dword	4B434150 ("PACK")
    dword	version
    ?????	filedata
    {
        dword	structsize
        dword	filestart
        dword	filesize
        bytes	name
    } rep
    dword	headerstart

v1.1
    dword	4B434150   ("PACK")
    dword	version    (0x00010100)
    dword   multiparts (if the pak size is larger than 4g)
    dword   usermagic  (user magic, default is 0)
    ?????	filedata
    {
        dword	structsize
        dword	filestart
        dword	filesize
        bytes	name
    } rep
    dword	headerstart
*/
#include <assert.h>
#ifndef SPK_SUPPORTED

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include "utils.h"
#include "borendian.h"
#include "stristr.h"
#include "packfile.h"
#include "soundmix.h"
#include "savedata.h"
#include "List.h"
#ifdef USEFILECACHE
#include "filecache.h"
#endif

#if WIN || LINUX
#include <dirent.h>
#endif

#if _POSIX_SOURCE || SYMBIAN
#define stricmp strcasecmp
#endif

#ifndef DC
#pragma pack(1)
#endif

#if VITA
#include "vitafcntl.h"
#endif

#ifdef VERBOSE
#define LOG2(...) printf(__VA_ARGS__)
#else
#define LOG2(...) /* no output */
#endif

typedef struct pakinfo
{
    unsigned int index;
    int fd;
    int64_t filesize;
    void *cdheader;
    void *header;
    int64_t headerstart;
    int64_t headersize;
    List *namelist;
} pakinfo_t;

typedef struct pakinfop
{
    pakinfo_t info;
    struct pakinfop *next;
} pakinfop_t;

/////////////////////////////////////////////////////////////////////////////
//
// Requirements for Compressed Packfiles.
//
#define PACKMAGIC 0x4B434150u
#define PACKVERSION 0x00000000u
#define PACKVERSION101 0x00010100u

#define MAXPACKHANDLES 8

/////////////////////////////////////////////////////////////////////////////
//
// This defines are only used for Cached code
// CACHEBLOCKSIZE*MAXCACHEBLOCKS is the size of the ever-present file cache
// cacheblocks must be 255 or less!
//
#ifdef USEFILECACHE
#define CACHEBLOCKSIZE (16 * CDSECTOR_SIZE)
#ifndef OPENDINGUX
#define MAXCACHEBLOCKS (96)
#else
#define MAXCACHEBLOCKS (8)
#endif
#endif

static int pak_initialized;

/////////////////////////////////////////////////////////////////////////////
//
// This variables are only used for Non-Cached code
//
static unsigned int pakfile_exists[MAXPACKHANDLES] = {0};
static int pakfile_fds[MAXPACKHANDLES];
static int64_t pakfile_sizes[MAXPACKHANDLES];
static int64_t pakfile_offs[MAXPACKHANDLES];

/////////////////////////////////////////////////////////////////////////////
//
// This variables are only used for with Caching code
//
static pakinfop_t *pakcache_pakinfop = NULL;
static unsigned int pakcache_exists[MAXPACKHANDLES] = {0};
static int pakcache_fhadles[MAXPACKHANDLES];
static int pakcache_fds[MAXPACKHANDLES];
static int64_t pakcache_starts[MAXPACKHANDLES];
static int64_t pakcache_sizes[MAXPACKHANDLES];
static int64_t pakcache_read_offs[MAXPACKHANDLES];
static int64_t pakcache_read_sizes[MAXPACKHANDLES];

/////////////////////////////////////////////////////////////////////////////
//
// Pointers to the Real Functions
//
typedef int (*openpackfile_t)(const char *, const char *);
typedef int (*readpackfile_t)(int, void *, int);
typedef int (*seekpackfile_t)(int, long long, int);
typedef int (*closepackfile_t)(int);

static openpackfile_t pOpenPackfile;
static readpackfile_t pReadPackfile;
static seekpackfile_t pSeekPackfile;
static closepackfile_t pClosePackfile;

/////////////////////////////////////////////////////////////////////////////

static char mytolower(const char c)
{
    if (c >= 'A' && c <= 'Z')
        return c + ('a' - 'A');
    else if (c == '\\')
        return '/';

    return c;
}

static void myfilenametolower(char *str)
{
    int i;
    for (i = 0; str[i]; i++)
        str[i] = mytolower(str[i]);
}

// we only return 0 on success, and non 0 on failure, to speed it up
static int myfilenamecmp(const char *a, size_t asize, const char *b, size_t bsize)
{
    if (a == b)
        return 0;

    if (asize != bsize)
        return 1;

    for (;;)
    {
        if (!*a)
        {
            if (*b)
                return -1;
            return 0; // default exit on match
        }
        if (!*b)
            return 1;

        if (*a == *b)
            goto cont;

        if (mytolower(*a) != mytolower(*b))
            return 1;
    cont:
        a++;
        b++;
    }

    return -2; // should never be reached
}

// Convert slashes (UNIX) to backslashes (DOS).
// Return a pointer to buffer with filename converted to DOS format.
static char *slashback(const char *sz)
{
    int i = 0;
    static char new[PACKFILE_PATH_MAX];
    while(sz[i] && i < PACKFILE_PATH_MAX - 1)
    {
        new[i] = sz[i];
        if(new[i] == '/')
        {
            new[i] = '\\';
        }
        ++i;
    }
    new[i] = 0;
    return new;
}

#ifndef WIN
// Convert backslashes (DOS) to forward slashes (everything else).
// Return a pointer to buffer with filename using forward slash as separator.
static char *slashfwd(const char *sz)
{
    int i = 0;
    static char new[PACKFILE_PATH_MAX];
    while(sz[i] && i < PACKFILE_PATH_MAX - 1)
    {
        new[i] = sz[i];
        if(new[i] == '\\')
        {
            new[i] = '/';
        }
        ++i;
    }
    new[i] = 0;
    return new;
}
#endif

static void gettitlename(char src[MAX_FILENAME_LEN], char dst[MAX_FILENAME_LEN])
{
    int i, x;
    int len = strlen(src);

    for (i = len - 1, x = 0; i >= 0; i--)
    {
        if ((src[i] == '/') || (src[i] == '\\'))
        {
            x = i + 1;
            break;
        }
    }

    for (i = 0; x < len; i++, x++)
        dst[i] = src[x];
}

#ifdef LINUX
static char *casesearch(const char *dir, const char *filepath)
{
    static char fullpath[PACKFILE_PATH_MAX];
    DIR *d;
    struct dirent *entry;
    char filename[PACKFILE_PATH_MAX] = {""}, *rest_of_path;
    int i = 0;

    LOG2("casesearch: %s, %s\n", dir, filepath);

    if ((d = opendir(dir)) == NULL)
        return NULL;

    // are we searching for a file or a directory?
    rest_of_path = strchr(filepath, '/');
    if (rest_of_path != NULL) // directory
    {
        if (rest_of_path - filepath <= 0)
            return NULL;

        strncat(filename, filepath, rest_of_path - filepath);
        rest_of_path++;
    }
    else
    {
        strcpy(filename, filepath); // file
    }

    while ((entry = readdir(d)) != NULL)
    {
        if (stricmp(entry->d_name, filename) == 0)
        {
            i = 1;
            break;
        }
    }

    // if (entry != NULL && entry->d_name != NULL)
    if (entry != NULL)
        sprintf(fullpath, "%s/%s", dir, entry->d_name);

    if (closedir(d))
        return NULL;

    if (i == 0)
        return NULL;

    return rest_of_path == NULL ? fullpath : casesearch(fullpath, rest_of_path);
}
#endif

#ifdef DC
// returns 0 if they match
static int isofilenamecmp(const char *filename, const char *isofilename, int isolen)
{
    for (; isolen > 0; isolen--)
    {
        char cf = *filename++;
        char ci = *isofilename++;
        if (!cf)
        {
            // allowed to omit the version on filename
            if (ci == ';' || ci == 0)
                return 0;
            return 1;
        }
        if (cf >= 'A' && cf <= 'Z')
            cf += 'a' - 'A';
        if (ci >= 'A' && ci <= 'Z')
            ci += 'a' - 'A';
        if (cf != ci)
            return 1;
    }
    // allowed to omit the version on isofilename too O_o
    if (*filename == ';' || *filename == 0)
        return 0;
    return 1;
}

// input: starting lba of the track
// returns starting lba of the file, or 0 on failure
static int findIsoFile(const char *filename, int lba, int *bytes)
{
    int dirlen;
    unsigned char sector[4096];
    int secofs;

    // read the root descriptor
    gdrom_readsectors(sector, lba + 16, 1);
    while (gdrom_poll())
        ;
    // get the root directory extent and size
    lba = 150 + readmsb32(sector + 156 + 6);
    dirlen = readmsb32(sector + 156 + 14);

    // at this point, lba is the lba of the root dir
    secofs = 4096;
    while (dirlen > 0)
    {
        if (secofs >= 4096 || ((secofs + sector[secofs]) > 4096))
        {
            memcpy(sector, sector + 2048, 2048);
            gdrom_readsectors(sector + 2048, lba, 1);
            while (gdrom_poll())
                ;
            lba++;
            secofs -= 2048;
        }
        if (!sector[secofs])
        {
            break;
        }
        if (!isofilenamecmp(filename, sector + secofs + 33, sector[secofs + 32]))
        {
            lba = 150 + readmsb32(sector + secofs + 6);
            if (bytes)
            {
                *bytes = readmsb32(sector + secofs + 14);
            }
            return lba;
        }
        secofs += sector[secofs];
        dirlen -= sector[secofs];
    }
    // didn't find the file
    return 0;
}
#endif

/////////////////////////////////////////////////////////////////////////////

static int getFreeFileHandle(void)
{
    int handle;
    for (handle = 0; handle < MAXPACKHANDLES; handle++) // Find free handle
    {
        if (!pakfile_exists[handle])
            return handle;
    }

    printf("no free handles\n"); // since this condition shuts down openbor, we can savely give more info.
    return -1;                   // No free handles
}

static int getFreeCacheHandle(void)
{
    int handle;
    for (handle = 0; handle < MAXPACKHANDLES; handle++) // Find free handle
    {
        if (!pakcache_exists[handle])
            return handle;
    }

    printf("no free handles\n"); // since this condition shuts down openbor, we can savely give more info.
    return -1;                   // No free handles
}

static int isValidFileHandle(int handle)
{
    if (handle < 0 || handle >= MAXPACKHANDLES)
        return 0;

    return pakfile_exists[handle];
}

static int isValidCachedHandle(int handle)
{
    if (handle < 0 || handle >= MAXPACKHANDLES)
        return 0;

    return pakcache_exists[handle];
}

static int isRawData()
{
#if WIN || LINUX
    DIR *d;
    if ((d = opendir("data")) == NULL)
        return 0;

    closedir(d);
    return 1;
#else
    return 0;
#endif
}

// returns number of sectors read successfully
static int getSectors(int fd, void *dest, unsigned int lba, int num)
{
#ifdef DC
    /*
        int max_num = (pak_size + (CDSECTOR_SIZE - 1)) / CDSECTOR_SIZE;

        if (lba + num > max_num)
            num = max_num - lba;
    */
    if (fd >= 0)
    {
        lseek(fd, lba * CDSECTOR_SIZE, SEEK_SET);
        read(fd, dest, num * CDSECTOR_SIZE);
    }
    else
    {
        gdrom_readsectors(dest, (-fd) + lba, num);
        while (gdrom_poll())
            ;
    }
#else
    lseek(fd, lba * CDSECTOR_SIZE, SEEK_SET);
    read(fd, dest, num * CDSECTOR_SIZE);
#endif

    return num;
}

static int createPakHeader(int fd, void **cdheader, void **header, int64_t headerstart, int64_t headersize)
{
    // let's cache it on CD sector boundaries
    int64_t cdheaderstart = headerstart & ~(CDSECTOR_SIZE - 1);
    int64_t cdheadersize = ((headersize + (headerstart - cdheaderstart)) + (CDSECTOR_SIZE - 1)) & ~(CDSECTOR_SIZE - 1);

    *cdheader = malloc(cdheadersize);
    if (!*cdheader)
    {
        printf("failed to malloc pak header\n");
        goto error_exit;
    }
    if (getSectors(fd, *cdheader, cdheaderstart / CDSECTOR_SIZE, cdheadersize / CDSECTOR_SIZE) != (cdheadersize / CDSECTOR_SIZE))
    {
        printf("failed to read pak header\n");
        goto error_exit;
    }

    *header = *cdheader + (headerstart & (CDSECTOR_SIZE - 1));

    return 0;

error_exit:
    if (*cdheader)
        free(*cdheader);
    return -1;
}

static List *createFilenameList(const void *header, int64_t headersize)
{
    List *list;
    uint32_t off;
    char filename[PACKFILE_PATH_MAX];

    list = malloc(sizeof(List));
    if (!list)
        return NULL;
    List_Init(list);

    off = 0;
    while (off + 12 < headersize)
    {
        strncpy(filename, (const char *)header + off + 12, PACKFILE_PATH_MAX - 1);
        myfilenametolower(filename);
        List_InsertAfter(list, (void *)off, filename);
        off += readlsb32((const unsigned char *)header + off);
    }

    return list;
}

static void destroyFilenameList(List *list)
{
    if (list)
    {
        List_Clear(list);
        free(list);
    }
}

static pakinfop_t *createPakinfop()
{
    return calloc(1, sizeof(pakinfop_t));
}

static void destroyPakinfop(pakinfop_t *infop)
{
    pakinfop_t *current, *next;

    current = infop;
    while (current)
    {
        next = current->next;
        if (current->info.fd)
            close(current->info.fd);
        if (current->info.cdheader)
            free(current->info.cdheader);
        if (current->info.namelist)
            destroyFilenameList(current->info.namelist);
        free(current);
        current = next;
    }
}

/////////////////////////////////////////////////////////////////////////////

static int openPackfilePre(const char *pakfilename, int64_t *pakfilesize, int cached)
{
    int pakfd;

    // Try to open packfile
    if ((pakfd = open(pakfilename, O_RDONLY | O_BINARY)) < 0)
    {
        LOG2("err open: %s\n", pakfilename);
        return -1;
    }

    // Get filesize
#if DC
    if (cached && cd_lba)
    {
        *pakfilesize = 0;
        if (findIsoFile(pakfilename, cd_lba, pakfilesize) <= 0)
        {
            printf("unable to find pak file on cd\n");
            close(pakfd);
            return -1;
        }
    }
    else
#endif
    {
        if ((*pakfilesize = lseek(pakfd, 0, SEEK_END)) < 0)
        {
            LOG2("err seek\n");
            close(pakfd);
            return -1;
        }
    }

    return pakfd;
}

static pakinfop_t *getPackfileInfo(const char *pakfilename, int cached)
{
    int i;
    pakinfop_t *head_infop = NULL, *cur_infop = NULL, *next_infop = NULL;
    pakinfo_t *info = NULL;
    uint32_t magic, version, multiparts;
    char multipart_fname[1024];
    unsigned char *sectors = NULL;
    int pakfd = -1;
    int64_t paksize, off;

    if ((pakfd = openPackfilePre(pakfilename, &paksize, cached)) < 0)
        return NULL;

    multiparts = 0;
    lseek(pakfd, 0, SEEK_SET);

    // Read magic dword ("PACK" identifier)
    if (read(pakfd, &magic, 4) != 4 || magic != SwapLSB32(PACKMAGIC))
    {
        LOG2("err magic\n");
        goto error_exit;
    }
    // Read version from packfile
    if (read(pakfd, &version, 4) != 4)
    {
        LOG2("err version\n");
        goto error_exit;
    }
    if (version == SwapLSB32(PACKVERSION101))
    {
        // Read multiparts from packfile
        if (read(pakfd, &multiparts, 4) != 4)
        {
            LOG2("err multiparts\n");
            goto error_exit;
        }
        multiparts = SwapLSB32(multiparts);
        multiparts = 1;
    }
    else if (version != SwapLSB32(PACKVERSION))
    {
        LOG2("unknow version: 0x%8X\n", SwapLSB32(PACKVERSION));
        goto error_exit;
    }

    sectors = malloc(CDSECTOR_SIZE * 2);
    if (!sectors)
    {
        LOG2("sector malloc failed\n");
        goto error_exit;
    }

    for (i = 0; i < multiparts + 1; i++)
    {
        next_infop = createPakinfop();
        if (!next_infop)
            goto error_exit;

        if (!cur_infop)
            cur_infop = head_infop = next_infop;
        else
            cur_infop->next = next_infop;

        info = &next_infop->info;
        info->index = i;
        info->fd = -1;

        if (i > 0)
        {
            snprintf(multipart_fname, 1024, "%s.%03d", pakfilename, i);
            pakfd = openPackfilePre(multipart_fname, &paksize, cached);
            if (pakfd < 0)
            {
                LOG2("err open: %s\n", multipart_fname);
                goto error_exit;
            }
        }

        info->fd = pakfd;
        info->filesize = paksize;
        pakfd = -1; // disable close

        off = paksize - 4;
        if (getSectors(info->fd, sectors, off / CDSECTOR_SIZE, 2) < 1)
        {
            LOG2("failed to read pak header start\n");
            goto error_exit;
        }

        info->headerstart = readlsb32(sectors + (off & (CDSECTOR_SIZE - 1)));
        if (info->headerstart >= info->filesize)
        {
            LOG2("invalid pak header start\n");
            goto error_exit;
        }

        info->headersize = paksize - info->headerstart - 4;
        if (info->headersize < 12)
        {
            LOG2("invalid pak header size\n");
            goto error_exit;
        }

        if (cached)
        {
            if (createPakHeader(info->fd, &info->cdheader, &info->header, info->headerstart, info->headersize) < 0)
                goto error_exit;

            info->namelist = createFilenameList(info->header, info->headersize);
            if (!info->namelist)
                goto error_exit;
        }

        cur_infop = next_infop;
    }

    free(sectors);
    return head_infop;

error_exit:
    if (pakfd >= 0)
        close(pakfd);
    if (sectors)
        free(sectors);
    if (head_infop)
        destroyPakinfop(head_infop);
    return NULL;
}

static int openPackfile(const char *filename, const char *pakfilename)
{
    int handle;
    int fd;
    pnamestruct pn;
    pakinfop_t *head_infop = NULL, *infop = NULL;
    pakinfo_t *info;
    int64_t off;
#ifdef LINUX
    char *fspath;
#endif

    handle = getFreeFileHandle();
    if (handle < 0)
        return -1;

#ifdef WIN
    // Convert slashes to backslashes
    filename = slashback(filename);
#else
    // Convert backslashes to slashes
    filename = slashfwd(filename);
#endif

    // Separate file present?
    if ((fd = open(filename, O_RDONLY | O_BINARY)) >= 0)
    {
        if ((pakfile_sizes[handle] = lseek(fd, 0, SEEK_END)) < 0)
        {
            LOG2("err handles 1\n");
            close(fd);
            return -1;
        }
        if (lseek(fd, 0, SEEK_SET) < 0)
        {
            LOG2("err handles 2\n");
            close(fd);
            return -1;
        }

        pakfile_fds[handle] = fd;
        return handle;
    }

#ifdef LINUX
    // Try a case-insensitive search for a separate file.
    fspath = casesearch(".", filename);
    if (fspath != NULL)
    {
        if ((fd = open(fspath, O_RDONLY | O_BINARY)) >= 0)
        {
            if ((pakfile_sizes[handle] = lseek(fd, 0, SEEK_END)) < 0)
            {
                LOG2("err handles 3\n");
                close(fd);
                return -1;
            }
            if (lseek(fd, 0, SEEK_SET) < 0)
            {
                LOG2("err handles 4\n");
                close(fd);
                return -1;
            }

            pakfile_fds[handle] = fd;
            return handle;
        }
    }
#endif

#ifndef WIN
    // Convert slashes to backslashes
    filename = slashback(filename);
#endif

    head_infop = getPackfileInfo(pakfilename, 0);
    if (!head_infop)
    {
        LOG2("failed to get pak info: %s\n", pakfilename);
        return -1;
    }

    infop = head_infop;
    while (infop)
    {
        info = &infop->info;

        // Seek to headerstart
        if (lseek(info->fd, info->headerstart, SEEK_SET) < 0)
        {
            LOG2("err headerstart 1\n");
            goto error_exit;
        }

        // Search for filename
        off = info->headerstart;
        while (read(info->fd, &pn, sizeof(pn)) > 12)
        {
            pn.filesize = SwapLSB32(pn.filesize);
            pn.filestart = SwapLSB32(pn.filestart);
            pn.pns_len = SwapLSB32(pn.pns_len);

            if (stricmp(filename, pn.namebuf) == 0)
            {
                pakfile_exists[handle] = 1;
                pakfile_fds[handle] = info->fd;
                pakfile_sizes[handle] = pn.filesize;
                pakfile_offs[handle] = 0;
                lseek(info->fd, pn.filestart, SEEK_SET);

                info->fd = -1; // disable close
                destroyPakinfop(head_infop);
                return handle;
            }

            off += pn.pns_len;
            if (lseek(info->fd, off, SEEK_SET) < 0)
            {
                LOG2("err seek handle\n");
                goto error_exit;
            }
        }

        infop = infop->next;
    }

error_exit:
    // Filename not found
    LOG2("err filename not found: %s\n", filename);
    if (head_infop)
        destroyPakinfop(head_infop);
    return -1;
}

static int closePackfile(int handle)
{
    LOG2("closePackfile called: h: %d\n", handle);

    if (!isValidFileHandle(handle))
        return -1;

    pakfile_exists[handle] = 0;
    close(pakfile_fds[handle]);
    pakfile_fds[handle] = -1;

    return 0;
}

static int seekPackfile(int handle, long long offset, int whence)
{
    long long desiredoffs;

    if (!isValidFileHandle(handle))
        return -1;

    switch (whence)
    {
    case SEEK_SET:
        desiredoffs = offset;
        break;
    case SEEK_CUR:
        desiredoffs = pakfile_offs[handle] + offset;
        break;
    case SEEK_END:
        desiredoffs = pakfile_sizes[handle] + offset;
        break;
    default:
        return -1;
    }

    if (desiredoffs > pakfile_sizes[handle])
        desiredoffs = pakfile_sizes[handle];
    if (desiredoffs < 0)
        desiredoffs = 0;

    desiredoffs -= pakfile_offs[handle];
    if ((lseek(pakfile_fds[handle], desiredoffs, SEEK_CUR)) < 0)
        return -1;

    pakfile_offs[handle] += desiredoffs;
    return pakfile_offs[handle];
}

static int readPackfile(int handle, void *buf, int len)
{
    if (!isValidFileHandle(handle))
        return -1;

    if (len < 0)
        return -1;
    if (len == 0)
        return 0;
    if (len + pakfile_offs[handle] > pakfile_sizes[handle])
        len = pakfile_sizes[handle] - pakfile_offs[handle];

    if ((len = read(pakfile_fds[handle], buf, len)) < 0)
        return -1;

    pakfile_offs[handle] += len;
    return len;
}

/////////////////////////////////////////////////////////////////////////////

static int openPackfileCached(const char *filename, const char *pakfilename)
{
    uint32_t off;
    int handle;
    char target[PACKFILE_PATH_MAX];
    Node *node;
    pakinfop_t *infop;

    if (pakfilename != packfile)
    {
        if (myfilenamecmp(pakfilename, strlen(pakfilename), packfile, strlen(packfile)) != 0)
        {
            printf("tried to open from unknown pack file (%s)\n", pakfilename);
            return -1;
        }
    }

    if (!pakcache_pakinfop)
    {
        printf("packfile info is null\n");
        return -1;
    }

    handle = getFreeCacheHandle();
    if (handle < 0)
        return -1;

    strncpy(target, filename, PACKFILE_PATH_MAX - 1);
    myfilenametolower(target);

    infop = pakcache_pakinfop;
    while (infop)
    {
        node = List_GetNodeByName(infop->info.namelist, target);
        if (node)
        {
            off = (uint32_t)node->value;

            pakcache_exists[handle] = 1;
            pakcache_fds[handle] = infop->info.fd;
            pakcache_fhadles[handle] = infop->info.index;
            pakcache_starts[handle] = readlsb32(infop->info.header + off + 4);
            pakcache_sizes[handle] = readlsb32(infop->info.header + off + 8);
            pakcache_read_offs[handle] = 0;
            pakcache_read_sizes[handle] = 0;

            return handle;
        }

        infop = infop->next;
    }

    // Filename not found
    LOG2("err filename not found: %s\n", filename);
    return -1;
}

static int closePackfileCached(int handle)
{
    if (!isValidCachedHandle(handle))
        return -1;

    pakcache_exists[handle] = 0;
    return 0;
}

static int seekPackfileCached(int handle, long long offset, int whence)
{
    if (!isValidCachedHandle(handle))
        return -1;

    switch (whence)
    {
    case SEEK_SET:
        pakcache_read_offs[handle] = offset;
        break;
    case SEEK_CUR:
        pakcache_read_offs[handle] += offset;
        break;
    case SEEK_END:
        pakcache_read_offs[handle] = pakcache_sizes[handle] + offset;
        break;
    default:
        return -1;
    }

    if (pakcache_read_offs[handle] > pakcache_sizes[handle])
        pakcache_read_offs[handle] = pakcache_sizes[handle];
    if (pakcache_read_offs[handle] < 0)
        pakcache_read_offs[handle] = 0;

    return pakcache_read_offs[handle];
}

static int readPackfileCached(int handle, void *buf, int len)
{
    int res = 0;
    int rlen;
    unsigned int off;
    char *dest;

    if (!isValidCachedHandle(handle))
        return -1;

    if (len < 0)
        return -1;
    if (len == 0)
        return 0;
    if ((len + pakcache_read_offs[handle]) > pakcache_sizes[handle])
        len = pakcache_sizes[handle] - pakcache_read_offs[handle];

    off = pakcache_starts[handle] + pakcache_read_offs[handle];
    dest = (char *)buf;

    lseek(pakcache_fds[handle], off, SEEK_SET);

    while (res < len)
    {
#ifdef USEFILECACHE
        unsigned int read_block = off / CACHEBLOCKSIZE;
        unsigned int read_off = off % CACHEBLOCKSIZE;
        rlen = CACHEBLOCKSIZE - read_off;
        if (rlen > (len - res))
            rlen = (len - res);

        rlen = filecache_read_block(pakcache_fhadles[handle], dest, read_block, read_off, rlen);
#else
        rlen = 128 * 1024;
        if (rlen > (len - res))
            rlen = (len - res);

        rlen = read(pakcache_fds[handle], dest, rlen);
#endif
        if (rlen <= 0)
            break;

        res += rlen;
        dest += rlen;
        off += rlen;
    }

    pakcache_read_offs[handle] += res;
    return res;
}

/////////////////////////////////////////////////////////////////////////////

int pak_is_supported(const char *filename)
{
    if (stricmp(filename, "menu.pak") == 0)
        return 0;

    const char *p = strrchr(filename, '.');
    if (p++ && stricmp(p, "pak") == 0)
        return 1;

    return 0;
}

void pak_set_mode(int mode)
{
    if (!mode)
    {
#ifdef DC
        fs_chdir("/cd");
#endif
        pOpenPackfile = openPackfile;
        pReadPackfile = readPackfile;
        pSeekPackfile = seekPackfile;
        pClosePackfile = closePackfile;
    }
    else
    {
        pOpenPackfile = openPackfileCached;
        pReadPackfile = readPackfileCached;
        pSeekPackfile = seekPackfileCached;
        pClosePackfile = closePackfileCached;
    }
}

int pak_init()
{
    pakinfop_t *infop;
    unsigned int paknum;

    if (pak_initialized)
    {
        printf("pak_init already initialized!");
        return 0;
    }

    if (isRawData())
    {
        pak_initialized = 1;
        pak_set_mode(0);
        return 0;
    }

    pakcache_pakinfop = getPackfileInfo(packfile, 1);
    if (!pakcache_pakinfop)
    {
        printf("failed to get pak info: %s\n", packfile);
        return 0;
    }

    paknum = 0;
    infop = pakcache_pakinfop;
    while (infop)
    {
        ++paknum;
        infop = infop->next;
    }

#ifdef USEFILECACHE
    filecache_init(paknum, MAXPACKHANDLES, MAXCACHEBLOCKS, CACHEBLOCKSIZE);

    infop = pakcache_pakinfop;
    while (infop)
    {
        filecache_set_handle(infop->info.index, infop->info.fd, infop->info.filesize);
        infop = infop->next;
    }
#endif

    pak_set_mode(1);
    pak_initialized = 1;
    return 1;
}

void pak_term()
{
    int i;

    if (!pak_initialized)
        return;

#ifdef USEFILECACHE
    filecache_term();
#endif

    if (pakcache_pakinfop)
    {
        destroyPakinfop(pakcache_pakinfop);
        pakcache_pakinfop = NULL;
    }

    for (i = 0; i < MAXPACKHANDLES; i++)
    {
        pakfile_exists[i] = 0;
        pakcache_exists[i] = 0;
    }

    pak_initialized = 0;
}

int pak_open(const char *filename, const char *pakfilename)
{
    LOG2("pak_open called: f: %s, p: %s, dest: %s\n", filename, pakfilename,
         pOpenPackfile == openPackfileCached ? "openPackCached"
                                             : (pOpenPackfile == openPackfile ? "openPackFile"
                                                                              : "unknown destination"));

    return pOpenPackfile(filename, pakfilename);
}

int pak_close(int handle)
{
    LOG2("pak_close called: h: %s, dest: %s\n", handle,
         pClosePackfile == closePackfileCached ? "closePackCached"
                                               : (pOpenPackfile == closePackfile ? "closePackFile"
                                                                                 : "unknown destination"));

    return pClosePackfile(handle);
}

int pak_seek(int handle, long long offset, int whence)
{
    return pSeekPackfile(handle, offset, whence);
}

int pak_read(int handle, void *buf, int len)
{
    return pReadPackfile(handle, buf, len);
}

int pak_eof(int handle)
{
    if (!isValidCachedHandle(handle))
        return -1;

    return (pakcache_read_offs[handle] >= pakcache_sizes[handle]);
}

/////////////////////////////////////////////////////////////////////////////

void pak_music_read(fileliststruct *filelist, int dListTotal)
{
    pnamestruct pn;
    int fd;
    int i;
    uint32_t off;
    uint32_t magic, version;
    char *p = NULL;

    for (i = 0; i < dListTotal; i++)
    {
        getBasePath(packfile, filelist[i].filename, 1);

        if (stristr(packfile, ".pak"))
        {
            memset(filelist[i].bgmTracks, 0, MAX_TRACKS * sizeof(unsigned int));
            filelist[i].nTracks = 0;

            fd = open(packfile, O_RDONLY | O_BINARY);
            if (fd < 0)
                continue;

            if (read(fd, &magic, 4) != 4 || magic != SwapLSB32(PACKMAGIC))
                goto closepak;

            if (read(fd, &version, 4) != 4 || (version != SwapLSB32(PACKVERSION) && (version != SwapLSB32(PACKVERSION101))))
                goto closepak;

            if (lseek(fd, -4, SEEK_END) < 0)
                goto closepak;

            if (read(fd, &off, 4) != 4)
                goto closepak;

            if (lseek(fd, off, SEEK_SET) < 0)
                goto closepak;

            while (read(fd, &pn, sizeof(pn)) > 12)
            {
                p = strrchr(pn.namebuf, '.');
                if ((p && (!stricmp(p, ".bor") || !stricmp(p, ".ogg"))) || (stristr(pn.namebuf, "music")))
                {
                    if (!stristr(pn.namebuf, ".bor") && !stristr(pn.namebuf, ".ogg"))
                        goto nextpn;

                    if (filelist[i].nTracks < MAX_TRACKS)
                    {
                        gettitlename(pn.namebuf, filelist[i].bgmFileName[filelist[i].nTracks]);
                        filelist[i].bgmTracks[filelist[i].nTracks] = off;
                        filelist[i].nTracks++;
                    }
                }

            nextpn:
                off += pn.pns_len;
                if (lseek(fd, off, SEEK_SET) < 0)
                    goto closepak;
            }

        closepak:
            close(fd);
        }
    }
}

int pak_music_play(fileliststruct *filelist, int bgmLoop, int curPos, int scrPos)
{
    pnamestruct pn;
    int fd;
    int len;
    unsigned int off;

    getBasePath(packfile, filelist[curPos + scrPos].filename, 1);

    fd = open(packfile, O_RDONLY | O_BINARY);
    if (fd < 0)
        return 0;

    if (stristr(packfile, ".pak"))
    {
        off = filelist[curPos + scrPos].bgmTracks[filelist[curPos + scrPos].bgmTrack];
        if (lseek(fd, off, SEEK_SET) < 0)
        {
            close(fd);
            return 0;
        }
        if ((len = read(fd, &pn, sizeof(pn))) > 12)
        {
            sound_open_music(pn.namebuf, packfile, savedata.musicvol, bgmLoop, 0);
        }
    }

    close(fd);
    return 1;
}

#endif
