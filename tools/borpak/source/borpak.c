/*
 * Copyright 2006 Luigi Auriemma
 * Copyright 2009-2011 Bryan Cain
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307 USA
 *
 * http://www.gnu.org/licenses/gpl.txt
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifdef WIN32
#include <direct.h>
#include <windows.h>
#include "stristr.h"
#include "scandir.h"

#define MKDIR(x) mkdir(x)
#define PATHSLASH '\\'
#else
#include <unistd.h>

#define stristr strcasestr
#define MKDIR(x) mkdir(x, 0755)
#define PATHSLASH '/'
#endif

#define FNAMEMAX 1024

#define FWRITE(X, Y, Z)          \
    if (fwrite(X, Y, 1, Z) != 1) \
        write_err();

#define PACKMAGIC 0x4B434150u
#define PACKVERSION 0x00000000u
#define PACKVERSION101 0x00010100u

int write_header(FILE *fd);
int write_multiparts(FILE *fd, uint32_t n);
int write_pns(FILE *fd);

int put_file(char *fname);
void get_file(FILE *fd, char *fname, uint32_t off, uint32_t size);
int recursive_dir(char *filedir);
uint32_t fdrinum(FILE *fd, int size);
void fdwinum(FILE *fd, uint32_t num, int size);
void write_err(void);
void std_err(void);
void winpause(void);

typedef struct
{
    uint32_t pns;
    uint32_t off;
    uint32_t size;
    char *name;
} pn_t;

typedef struct pnp_t
{
    pn_t pn;
    struct pnp_t *next;
    struct pnp_t *prev;
} pnp_t;

#define MAX_PAK_SIZE ((1llu << 32) - 1)
static pnp_t *pak_pnp = NULL;
static FILE *pak_fd = NULL;
static int64_t pak_size = 0;
static char pak_fname[1024];
static uint32_t pak_multiparts = 0;
static uint32_t pak_files = 0;

int main(int argc, char *argv[])
{
    pnp_t *ps, *psfree;
    pn_t pn;
    uint32_t packver, packnum, packcustom;
    uint32_t off, i, n, len;
    int list = 0, build = 0;
    char pack[4], curdir[512], multipart_fname[1024];
    char *dir = NULL, *patt = NULL, *fname = NULL;

    setbuf(stdout, NULL);
#ifdef WIN32
    atexit(winpause);
#endif

    fputs("\n"
          "BOR PAK extractor/builder v0.1\n"
          "originally by Luigi Auriemma\n"
          "e-mail: aluigi@autistici.org\n"
          "web:    aluigi.org\n"
          "\n"
          "Updated to v0.2 by SX\n"
          "e-mail: sumolx@gmail.com\n"
          "web:    http://www.lavalit.com\n"
          "\n"
          "Updated to v0.3 by Plombo\n"
          "web:    http://www.lavalit.com\n"
          "\n",
          stdout);

    if (argc < 2)
    {
        printf("\n"
               "Usage: %s [options] <file.PAK>\n"
               "\n"
               "-d DIR   files folder, default is the current\n"
               "-b       build a PAK from the files folder, default is extraction\n"
               "-l       list files without extracting\n"
               "-p PAT   extract only the files which contain PAT in their name\n"
               "\n",
               argv[0]);
        exit(1);
    }

    argc--;
    for (i = 1; i < argc; i++)
    {
        if (argv[i][0] != '-')
            break;
        switch (argv[i][1])
        {
        case 'd':
            dir = argv[++i];
            break;
        case 'b':
            build = 1;
            break;
        case 'l':
            list = 1;
            break;
        case 'p':
            patt = argv[++i];
            break;
        default:
        {
            printf("\nError: wrong command-line argument (%s)\n\n", argv[i]);
            exit(1);
        }
        break;
        }
    }
    fname = argv[argc];

    if (build)
    {
        if (!dir)
        {
            printf("\n"
                   "Error: please specify the files directory with the -d option and don't specify\n"
                   "       the current\n\n");
            exit(1);
        }

        printf("- open file: %s\n", fname);
        printf("- directory: %s\n\n", dir);
        pak_fd = fopen(fname, "rb");
        if (pak_fd)
        {
            fclose(pak_fd);
            printf("- a file with the same name already exists, overwrite? (y/N)\n  ");
            fflush(stdin);
            if (tolower(fgetc(stdin)) != 'y')
                exit(1);
        }

        strcpy(pak_fname, fname);
        pak_fd = fopen(fname, "wb");
        if (!pak_fd)
            std_err();

        write_header(pak_fd);

        printf(
            "    offset       size   filename\n"
            "--------------------------------\n");

        if (recursive_dir(dir) < 0)
        {
            printf("\nError: an error occurred during the directory scanning\n");
            goto quit;
        }

        write_pns(pak_fd);
        fclose(pak_fd);

        pak_fd = fopen(fname, "rb+");
        write_multiparts(pak_fd, pak_multiparts);
        fclose(pak_fd);
    }
    else
    {
        printf("- open file: %s\n", fname);
        pak_fd = fopen(fname, "rb");
        if (!pak_fd)
            std_err();

        if (dir)
        {
            printf("- change directory: %s\n", dir);
            if (chdir(dir) < 0)
                std_err();
        }

        if (fseeko64(pak_fd, 0, SEEK_END) < 0)
            std_err();
        pak_size = ftello64(pak_fd);
        fseeko64(pak_fd, 0, SEEK_SET);

        if (!fread(pack, 4, 1, pak_fd))
            goto quit;
        if (memcmp(pack, "PACK", 4))
            goto quit;

        packver = fdrinum(pak_fd, 32);
        packnum = 1;
        if (packver == PACKVERSION101)
            packnum += fdrinum(pak_fd, 32); // multiparts
        packcustom = fdrinum(pak_fd, 32);

        for (i = 0; i < packnum; i++)
        {
            if (i > 0)
            {
                snprintf(multipart_fname, 1024, "%s.%03d", fname, i);
                printf("- open file: %s\n", multipart_fname);
                pak_fd = fopen(multipart_fname, "rb");
                if (fseeko64(pak_fd, 0, SEEK_END) < 0)
                    std_err();
                pak_size = ftello64(pak_fd);
                fseeko64(pak_fd, 0, SEEK_SET);
            }

            if (!pak_fd)
                std_err();

            if (fseeko64(pak_fd, -4, SEEK_END) < 0)
                std_err();

            off = fdrinum(pak_fd, 32);
#ifdef BORPAK_ENCRYPT_PAK_MAGIC
            off ^= BORPAK_ENCRYPT_KEY;
#endif
            if (fseeko64(pak_fd, off, SEEK_SET) < 0)
                std_err();

            printf("- files info offset: %08x\n", off);
            printf(
                "    offset       size   filename\n"
                "--------------------------------\n");

            while (off + 12 < pak_size)
            {
                pn.pns = fdrinum(pak_fd, 32);
                pn.off = fdrinum(pak_fd, 32);
                pn.size = fdrinum(pak_fd, 32);
#ifdef BORPAK_ENCRYPT_PAK_MAGIC
                pn.pns ^= BORPAK_ENCRYPT_KEY;
                pn.off ^= BORPAK_ENCRYPT_KEY;
                pn.size ^= BORPAK_ENCRYPT_KEY;
#endif

                len = pn.pns - 12;
                if (len <= 0)
                    break;
                pn.name = malloc(len + 1);
                if (!pn.name)
                    std_err();

                if (!fread(pn.name, len, 1, pak_fd))
                    break;

                if (!patt || (patt && stristr(pn.name, patt)))
                {
                    printf("  %08x %10u   %s\n", pn.off, pn.size, pn.name);
                    if (!list)
                        get_file(pak_fd, pn.name, pn.off, pn.size);
                    ++pak_files;
                }

                free(pn.name);
                off += pn.pns;
                if (fseeko64(pak_fd, off, SEEK_SET) < 0)
                    std_err();
            }

            fclose(pak_fd);
        }
    }

quit:
    printf("- finished: %d files\n", pak_files);
    printf("- current directory: %s\n", getcwd(curdir, sizeof(curdir)));

    return 0;
}

int write_header(FILE *fd)
{
    fseeko64(fd, 0, SEEK_SET);
    FWRITE("PACK", 4, fd);           // 标记
    fdwinum(fd, PACKVERSION101, 32); // 版本
    fdwinum(fd, 0, 32);              // 分卷数 (分卷数记录在主pak里，会在所有文件都打包完后再写入)
#ifdef BORPAK_ENCRYPT_PAK_MAGIC
    fdwinum(fd, BORPAK_ENCRYPT_PAK_MAGIC, 32);
#else
    fdwinum(fd, 0, 32); // 用户标记 (默认为0，如果你一些自定义，比如加密等行为，这个值可用来判断)
#endif
}

int write_multiparts(FILE *fd, uint32_t n)
{
    fseeko64(fd, 8, SEEK_SET);
    fdwinum(fd, n, 32);
}

int write_pns(FILE *fd)
{
    pnp_t *ps;
    uint32_t off;
    uint32_t i, n;
    uint32_t pnz = 0;

    pnz = 0;
    for (ps = pak_pnp; ps; ps = ps->next)
        ++pnz;

    if (pnz == 0)
        return (-1);

    // fflush(fd);
    off = ftello64(fd);
    fseeko64(fd, off, SEEK_SET);

    // 对排序进行打乱 (避免被人轻意获取偏移，这不会影响正常的pak解包)
    srand(time(NULL));
    do
    {
        n = rand() % pnz;
    } while (n == 0);
    for (i = 0, ps = pak_pnp; i < n && ps; ++i, ps = ps->next)
        ;

    while (ps)
    {
#ifdef BORPAK_ENCRYPT_PAK_MAGIC
        fdwinum(fd, ps->pn.pns ^ BORPAK_ENCRYPT_KEY, 32);
        fdwinum(fd, ps->pn.off ^ BORPAK_ENCRYPT_KEY, 32);
        fdwinum(fd, ps->pn.size ^ BORPAK_ENCRYPT_KEY, 32);
#else
        fdwinum(fd, ps->pn.pns, 32);
        fdwinum(fd, ps->pn.off, 32);
        fdwinum(fd, ps->pn.size, 32);
#endif
        FWRITE(ps->pn.name, ps->pn.pns - 12, fd);

        if (ps->prev)
            ps->prev->next = ps->next;
        if (ps->next)
            ps->next->prev = ps->prev;
        if (pak_pnp == ps)
            pak_pnp = ps->next;
        free(ps->pn.name);
        free(ps);
        ++pak_files;
        if (--pnz == 0)
            break;

        n = rand() % pnz;
        for (i = 0, ps = pak_pnp; i < n && ps; ++i, ps = ps->next)
            ;
    }
    pak_pnp = NULL;

    // 索引表起始位置
#ifdef BORPAK_ENCRYPT_PAK_MAGIC
    fdwinum(fd, off ^ BORPAK_ENCRYPT_KEY, 32);
#else
    fdwinum(fd, off, 32);
#endif

    return (0);
}

int put_file(char *fname)
{
    pnp_t *ps, *next;
    FILE *fdi;
    uint32_t len, pns;
    int64_t off, size, total_pns;
    uint64_t total_size = 0;
    unsigned char buff[8192];
    char multipart_fname[1024];
    char *p;

    // printf("  %s\r", fname);
    fdi = fopen(fname, "rb");
    if (!fdi)
        std_err();

    fseeko64(fdi, 0, SEEK_END);
    size = ftello64(fdi);
    fseeko64(fdi, 0, SEEK_SET);

    // fflush(fd);
    off = ftello64(pak_fd);
    fseeko64(pak_fd, off, SEEK_SET);

    if (fname[0] == '.')
        fname += 2; /* skip .\ */

    for (p = fname; *p; p++)
    { // WIN mode
        if (*p == '/')
        {
            *p = '\\';
        }
        /* else
        {
            *p = toupper(*p);
        } */
    }

    len = strlen(fname) + 1;
    pns = 12 + len;

    total_pns = 0;
    for (ps = pak_pnp; ps; ps = ps->next)
    {
        total_pns += ps->pn.pns;
        if (!ps->next)
            break;
    }
    total_pns += pns;

    // 当前所需总大小: 当前pak大小+添加文件大小+索引总大小+索引头部偏移值
    total_size = off + size + total_pns + 4;

    // 如果所需总大小大于4g，创建分卷
    if (total_size > MAX_PAK_SIZE)
    {
        write_pns(pak_fd);
        ps = NULL;
        total_pns = pns;
        fclose(pak_fd);

        snprintf(multipart_fname, 1024, "%s.%03d", pak_fname, ++pak_multiparts);
        printf("- create file: %s\n", multipart_fname);
        pak_fd = fopen(multipart_fname, "wb");
        if (!pak_fd)
            std_err();

        write_header(pak_fd);
        off = ftello64(pak_fd);
        fseeko64(pak_fd, off, SEEK_SET);

        // 再次检测，如果所需总大小大于4g，报错退出
        total_size = off + size + total_pns + 4;
        if (total_size > MAX_PAK_SIZE)
            std_err();

        printf(
            "    offset       size   filename\n"
            "--------------------------------\n");
    }

    next = malloc(sizeof(pnp_t));
    if (!next)
        std_err();

    next->pn.pns = pns;
    next->pn.off = off;
    next->pn.size = size;
    next->pn.name = malloc(len);
    if (!next->pn.name)
        std_err();
    memcpy(next->pn.name, fname, len);

    next->prev = ps;
    next->next = NULL;
    if (!ps)
        pak_pnp = next;
    else
        ps->next = next;

    // 写入文件
    while ((len = fread(buff, 1, sizeof(buff), fdi)) > 0)
        FWRITE(buff, len, pak_fd);

    fclose(fdi);

    printf("  %08x %10u   %s\n", next->pn.off, next->pn.size, next->pn.name);
    return (0);
}

void get_file(FILE *fd, char *fname, uint32_t off, uint32_t size)
{
    FILE *fdo;
    int rlen, len;
    unsigned char buff[8192];
    char *p;

    if (fseeko64(fd, off, SEEK_SET) < 0)
        std_err();

    for (p = fname; *p; p++)
    {
        if ((*p == '\\') || (*p == '/'))
        {
            *p = 0;
            MKDIR(fname);
            *p = PATHSLASH;
        }
        else
        {
            *p = tolower(*p);
        }
    }

    fdo = fopen(fname, "wb");
    if (!fdo)
        std_err();

    for (rlen = sizeof(buff); size; size -= len)
    {
        if (size < rlen)
            rlen = size;
        len = fread(buff, 1, rlen, fd);
        if (!len)
            break;
        FWRITE(buff, len, fdo);
    }

    fclose(fdo);
}

uint32_t fdrinum(FILE *fd, int size)
{
    uint32_t num;
    int i;
    unsigned char tmp[sizeof(uint32_t)];

    size >>= 3;
    fread(tmp, size, 1, fd);
    for (num = i = 0; i < size; i++)
    {
        num |= (tmp[i] << (i << 3));
    }
    return (num);
}

void fdwinum(FILE *fd, uint32_t num, int size)
{
    int i;
    unsigned char tmp[sizeof(uint32_t)];

    size >>= 3;
    for (i = 0; i < size; i++)
    {
        tmp[i] = (num >> (i << 3)) & 0xff;
    }
    FWRITE(tmp, size, fd);
}

int recursive_dir(char *filedir)
{
    char tcDir[FNAMEMAX];

    struct stat xstat;
    struct dirent **namelist;
    int n,
        i;
    uint32_t size;

    n = scandir(filedir, &namelist, NULL, alphasort);
    if (n < 0)
    {
        if (stat(filedir, &xstat) < 0)
        {
            printf("**** %s", filedir);
            std_err();
        }

        if (put_file(filedir) < 0)
            return (-1);
    }
    else
    {
        for (i = 0; i < n; i++)
        { // Changed by Plombo
            if (!strcmp(namelist[i]->d_name, ".") || !strcmp(namelist[i]->d_name, ".."))
                continue;

            sprintf(tcDir, "%s/%s", filedir, namelist[i]->d_name);

            if (stat(tcDir, &xstat) < 0)
            {
                printf("**** %s", tcDir);
                std_err();
            }
            if (S_ISDIR(xstat.st_mode))
            {
                if (recursive_dir(tcDir) < 0)
                    goto quit;
            }
            else
            {
                if (put_file(tcDir) < 0)
                    goto quit;
            }
            free(namelist[i]);
        }
        free(namelist);
    }

    return (0);
quit:
    for (; i < n; i++)
    {
        free(namelist[i]);
    }
    free(namelist);
    return (-1);
}

void write_err(void)
{
    printf("\nError: write error; probably out of disk space\n\n");
    exit(1);
}

void std_err(void)
{
    perror("\nError");
    exit(1);
}

void winpause(void)
{
    system("pause");
}
