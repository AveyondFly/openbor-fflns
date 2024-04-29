// The newlib_vita lseek uses sceIoLseek32, which cannot handle files larger than 2GB.
// So we need to use sceIoLseek.

#include <stdarg.h>
#include <fcntl.h>
#include <psp2/io/fcntl.h>

static int fcntl2sony(int flags)
{
    int out = 0;
    if (flags & O_RDWR)
        out |= SCE_O_RDWR;
    else if (flags & O_WRONLY)
        out |= SCE_O_WRONLY;
    else
        out |= SCE_O_RDONLY;
    if (flags & O_NONBLOCK)
        out |= SCE_O_NBLOCK;
    if (flags & O_APPEND)
        out |= SCE_O_APPEND;
    if (flags & O_CREAT)
        out |= SCE_O_CREAT;
    if (flags & O_TRUNC)
        out |= SCE_O_TRUNC;
    if (flags & O_EXCL)
        out |= SCE_O_EXCL;
    return out;
}

int vita_open(const char *file, int flags, ...)
{
    va_list ap;
    int ret;

    va_start(ap, flags);
    ret = sceIoOpen(file, fcntl2sony(flags), va_arg(ap, int));
    va_end(ap);
    return ret;
}
