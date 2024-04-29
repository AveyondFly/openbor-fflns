#ifndef VITAFCNTL_H
#define VITAFCNTL_H

#include <psp2/io/fcntl.h>

int vita_open(const char *, int, ...);
#define vita_close sceIoClose
#define vita_lseek sceIoLseek
#define vita_read sceIoRead
#define vita_write sceIoWrite

#define open vita_open
#define close vita_close
#define lseek vita_lseek
#define read vita_read
#define write vita_write

#endif
