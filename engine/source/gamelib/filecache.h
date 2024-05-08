/////////////////////////////////////////////////////////////////////////////
//
// filecache - code for background file reading/caching
//
/////////////////////////////////////////////////////////////////////////////

#ifndef FILECACHE_H
#define FILECACHE_H

int filecache_init(unsigned int nfilehandles, unsigned int ncachehandles, unsigned int ncacheblocks, unsigned int cacheblocksize);
void filecache_term(void);

int filecache_set_handle(int handle, int fd, unsigned int filesize);
int filecache_read_block(int handle, void *buf, unsigned int read_block, unsigned int read_off, unsigned int read_size);

#endif
