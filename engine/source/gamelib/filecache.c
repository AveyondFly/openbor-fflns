/////////////////////////////////////////////////////////////////////////////
//
// filecachedata - code for background file reading/caching
//
/////////////////////////////////////////////////////////////////////////////

#ifdef USEFILECACHE

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "utils.h"
#include "packfile.h"
#include "filecache.h"

#ifdef DC
#include "gdrom.h"
#endif

#ifdef PSP
#include <pspsuspend.h>
#endif

#if VITA
#include "vitafcntl.h"
#endif

typedef struct filehandle
{
    int fd;
    unsigned int nfilecdsectors;
    unsigned int nfileblocks;
    int16_t *file2cachemap;

    unsigned int cacheblocksize;
    uint8_t ncacheblocks;
    unsigned int cachesize;
    char *cachedata;
    char *cachehead;
    int64_t *cache2filemap;
    uint32_t *cacheuseds;
    uint32_t cacheusedcount;
    unsigned int cachelastused;
} filehandle_t;

typedef struct cachehandle
{
    unsigned int exist;
    int fhandle;
    unsigned int available;
    unsigned int read_start;
    unsigned int read_off;
    unsigned int read_size;
} cachehandle_t;

/////////////////////////////////////////////////////////////////////////////

#define BLOCK_ALIGNMENT 64u // 64-byte-align
// #define FILECACHE_MIN_RUN_SIZE 131072u // 98304, 131072, 262144

static unsigned int filecache_initialized = 0;
static unsigned int max_filehandles = 0;
static filehandle_t *filehandles = NULL;
static unsigned int max_cachehandles = 0;
static cachehandle_t *cachehandles = NULL;

/////////////////////////////////////////////////////////////////////////////

static int isValidFileHandle(int handle)
{
    if (!filehandles || handle < 0 || handle >= max_filehandles)
        return 0;

    return 1;
}

static void destroyFilehandles()
{
    int i;
    if (filehandles)
    {
        for (i = 0; i < max_filehandles; i++)
        {
            if (filehandles[i].cachedata)
            {
#ifdef PSP
                // Release 4 MBytes of reserved space by PSP.
                if (sceKernelVolatileMemUnlock(0))
                {
                    printf("Error allocation filecachedata!\n");
                    borExit(0);
                }
#elif DC
                filehandles[i].cachedata = NULL;
#else
                free(filehandles[i].cachedata);
#endif
            }

            if (filehandles[i].file2cachemap)
                free(filehandles[i].file2cachemap);
            if (filehandles[i].cache2filemap)
                free(filehandles[i].cache2filemap);
        }
        free(filehandles);
        filehandles = NULL;
    }
}

static void destroyCachehandles()
{
    if (cachehandles)
    {
        free(cachehandles);
        cachehandles = NULL;
    }
}

static void updateCacheBlockUsed(unsigned int handle, unsigned int block)
{
    unsigned int i;

    if (block >= filehandles[handle].ncacheblocks)
        return;

    if (block == filehandles[handle].cachelastused)
        return;

    // Check overflow
    if (filehandles[handle].cacheusedcount == 0xFFFFFFFF)
    {
        for (i = 0; i < filehandles[handle].ncacheblocks; i++)
            filehandles[handle].cacheuseds[i] >>= 1;
        filehandles[handle].cacheusedcount >>= 1;
    }

    // Set LRU
    filehandles[handle].cacheuseds[block] = ++filehandles[handle].cacheusedcount;
    filehandles[handle].cachelastused = block;
}

static unsigned int findCacheBlockLRU(unsigned int handle)
{
    int i;
    unsigned int least_used_block = 0;

    for (i = 0; i < filehandles[handle].ncacheblocks; i++)
    {
        if (filehandles[handle].cacheuseds[i] == 0)
            return i;

        if (filehandles[handle].cacheuseds[i] < filehandles[handle].cacheuseds[least_used_block])
            least_used_block = i;
    }

    return least_used_block;
}

// attempt to read a block, returns the number of read bytes or 0 on error
int filecache_read_block(int handle, void *buf, unsigned int read_block, unsigned int read_off, unsigned int read_size)
{
    unsigned int cached_block;
    unsigned int off;
    void *cache_start;

    if (!isValidFileHandle(handle))
        return 0;

    if (read_block >= filehandles[handle].nfileblocks)
        return 0;

    if (read_off >= filehandles[handle].cacheblocksize)
        return 0;

    if (read_off + read_size > filehandles[handle].cacheblocksize)
        read_size = filehandles[handle].cacheblocksize - read_off;

    // Check cached block
    cached_block = filehandles[handle].file2cachemap[read_block];
    if (cached_block >= 0 && filehandles[handle].cache2filemap[cached_block] == read_block)
        goto copy_cacheblock;

    cached_block = findCacheBlockLRU(handle);
    cache_start = filehandles[handle].cachehead + (cached_block * filehandles[handle].cacheblocksize);

    off = read_block * filehandles[handle].cacheblocksize;
#ifdef DC
    if (filehandles[handle].fd < 0)
    {
        int lba = off / CDSECTOR_SIZE;
        int read_sectors = filehandles[handle].cacheblocksize / CDSECTOR_SIZE;
        // definitely do not go out of bounds here
        if ((lba + read_sectors) > filehandles[handle].nfilecdsectors)
        {
            read_sectors = filehandles[handle].nfilecdsectors - lba;
        }
        // gdrom reads are non-blocking
        gdrom_readsectors(cache_start, (-filehandles[handle].fd) + lba, read_sectors);
    }
    else
#endif
    {
        if (lseek(filehandles[handle].fd, off, SEEK_SET) < 0)
            return 0;
        read(filehandles[handle].fd, cache_start, filehandles[handle].cacheblocksize);
        filehandles[handle].file2cachemap[read_block] = cached_block;
        filehandles[handle].cache2filemap[cached_block] = read_block;
    }

copy_cacheblock:
    updateCacheBlockUsed(handle, cached_block);
    cache_start = filehandles[handle].cachehead + (cached_block * filehandles[handle].cacheblocksize) + read_off;
    memcpy(buf, cache_start, read_size);

    return read_size;
}

int filecache_set_handle(int handle, int fd, unsigned int filesize)
{
    int i;

    if (!filehandles || handle >= max_filehandles)
        return -1;

    filehandles[handle].fd = fd;
    filehandles[handle].nfilecdsectors = (filesize + CDSECTOR_SIZE - 1) / CDSECTOR_SIZE;
    filehandles[handle].nfileblocks = ((filehandles[handle].nfilecdsectors * CDSECTOR_SIZE) +
                                       (filehandles[handle].cacheblocksize - 1)) /
                                      filehandles[handle].cacheblocksize;

    filehandles[handle].file2cachemap = malloc(filehandles[handle].nfileblocks * sizeof(int16_t));
    if (filehandles[handle].file2cachemap)
        return -1;

    for (i = 0; i < filehandles[handle].nfileblocks; i++) // init to -1
        filehandles[handle].file2cachemap[i] = -1;

    return 0;
}

int filecache_init(unsigned int nfilehandles, unsigned int ncachehandles, unsigned int ncacheblocks, unsigned int cacheblocksize)
{
    int i, j;
    unsigned int cachesize;
#ifdef PSP
    int size;
#endif

    if (filecache_initialized)
    {
        printf("filecache_init already initialized!");
        return 0;
    }

    ncacheblocks &= 0xFF; // limit: 1 ~ 255
    cachesize = ncacheblocks * cacheblocksize + BLOCK_ALIGNMENT;

    filehandles = calloc(nfilehandles, sizeof(filehandle_t));
    if (!filehandles)
        goto error_exit;
    max_filehandles = nfilehandles;

    for (i = 0; i < nfilehandles; i++)
    {
        filehandles[i].fd = -1;
        filehandles[i].ncacheblocks = ncacheblocks;
        filehandles[i].cacheblocksize = cacheblocksize;
        filehandles[i].cachesize = cachesize;
#ifdef PSP
        // This will give us the extra 4 MBytes of reserved space by PSP.
        if (sceKernelVolatileMemLock(0, (void *)&filehandles[i].cachedata, &filehandles[i].cachesize))
        {
            printf("Error allocation filecache_data!\n");
            borExit(0);
        }
#elif DC
        filehandles[i].cachedata = (void *)(0xA5500000 - BLOCK_ALIGNMENT);
#else
        filehandles[i].cachedata = malloc(cachesize);
        if (!filehandles[i].cachedata)
            goto error_exit;
#endif
        filehandles[i].cachehead = filehandles[i].cachedata + (BLOCK_ALIGNMENT - (((unsigned long)filehandles[i].cachedata) & (BLOCK_ALIGNMENT - 1)));

        filehandles[i].cache2filemap = malloc(ncacheblocks * sizeof(int64_t));
        if (!filehandles[i].cache2filemap)
            goto error_exit;

        for (j = 0; j < filehandles[i].ncacheblocks; j++) // init to -1
            filehandles[i].cache2filemap[j] = -1;

        filehandles[i].cacheuseds = calloc(ncacheblocks, sizeof(uint32_t));
        if (!filehandles[i].cacheuseds)
            goto error_exit;
    }

    cachehandles = calloc(ncachehandles, sizeof(cachehandle_t));
    if (!cachehandles)
        goto error_exit;
    max_cachehandles = ncachehandles;

    filecache_initialized = 1;
    return 1;

error_exit:
    if (filehandles)
        destroyFilehandles();
    if (cachehandles)
        destroyCachehandles();
    return 0;
}

void filecache_term()
{
    filecache_initialized = 0;
    if (filehandles)
        destroyFilehandles();
    if (cachehandles)
        destroyCachehandles();
}

#endif
