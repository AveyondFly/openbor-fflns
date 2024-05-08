/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * Licensed under a BSD-style license, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) 2004 - 2017 OpenBOR Team
 */

#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <psp2/ctrl.h>
#include <psp2/io/dirent.h>
#include <psp2/kernel/threadmgr.h>
#include <png.h>
#include "libvita2d/include/vita2d.h"
#include "vitaport.h"
#include "video.h"
#include "types.h"
#include "utils.h"
#include "packfile.h"
#include "stristr.h"
#include "screen.h"
#include "loadimg.h"
#include "timer.h"
#include "version.h"

#include "pngdec.h"
#include "../resources/OpenBOR_Menu_480x272_Sony_png.h"

#define RGB32(R, G, B) ((0xFF << 24) | (B << 16) | ((G) << 8) | (R))
#define RGB(R, G, B) RGB32(R, G, B)

#define BLACK RGB(0, 0, 0)
#define WHITE RGB(255, 255, 255)
#define RED RGB(255, 0, 0)
#define GREEN RGB(0, 255, 0)
#define BLUE RGB(0, 0, 255)
#define YELLOW RGB(255, 255, 0)
#define PURPLE RGB(255, 0, 255)
#define ORANGE RGB(255, 128, 0)
#define GRAY RGB(112, 128, 144)
#define LIGHT_GRAY RGB(223, 223, 223)
#define DARK_RED RGB(128, 0, 0)
#define DARK_GREEN RGB(0, 128, 0)
#define DARK_BLUE RGB(0, 0, 128)

#define LOG_SCREEN_TOP 2
#define LOG_SCREEN_END 26

#define printText(x, y, col, backcol, fill, ...) \
    vita2d_pvf_draw_textf(Font, x, y, col, __VA_ARGS__)

enum
{
    PAD_UP,
    PAD_DOWN,
    PAD_LIFT,
    PAD_RIGHT,
    PAD_CROSS,
    PAD_CIRCLE,
    PAD_SQUARE,
    PAD_TRIANGLE,
    PAD_N_BUTTONS,
};

typedef struct
{
    stringptr *buf;
    int *pos;
    int line;
    int rows;
    char ready;
} s_logfile;

typedef uint8_t Pad[PAD_N_BUTTONS];

static SceUID PreviewThid = -1;
static uint8_t bPreviewTheadStop = 0;
static vita2d_texture *BgTexture = NULL;
static vita2d_pvf *Font = NULL;
static int LineHeight = 0;
static int dListTotal = 0;
static int dListTopPosition = 0;
static int dListFocusPosition = 0;
static int dListMaxDisplay = 17;
static int which_logfile = OPENBOR_LOG;
static fileliststruct *filelist;
static s_logfile logfile[2];

static Pad current_pad = {0}, old_pad = {0}, pressed_pad = {0}, hold_pad = {0};
static Pad hold_count = {0};

typedef int (*ControlInput)();
static ControlInput pControl;

static int ControlMenu();

static int Control()
{
    return pControl();
}

static void refreshInput()
{
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    sceCtrlPeekBufferPositive(0, &pad, 1);

    memcpy(old_pad, current_pad, sizeof(Pad));
    memset(current_pad, 0, sizeof(Pad));

    // read left analog stick
    if (pad.ly <= 0x30)
        pad.buttons |= SCE_CTRL_UP;
    if (pad.ly >= 0xC0)
        pad.buttons |= SCE_CTRL_DOWN;
    if (pad.lx <= 0x30)
        pad.buttons |= SCE_CTRL_LEFT;
    if (pad.lx >= 0xC0)
        pad.buttons |= SCE_CTRL_RIGHT;

    if (pad.buttons & SCE_CTRL_UP)
        current_pad[PAD_UP] = 1;
    if (pad.buttons & SCE_CTRL_DOWN)
        current_pad[PAD_DOWN] = 1;
    if (pad.buttons & SCE_CTRL_LEFT)
        current_pad[PAD_LIFT] = 1;
    if (pad.buttons & SCE_CTRL_RIGHT)
        current_pad[PAD_RIGHT] = 1;
    if (pad.buttons & SCE_CTRL_CROSS)
        current_pad[PAD_CROSS] = 1;
    if (pad.buttons & SCE_CTRL_CIRCLE)
        current_pad[PAD_CIRCLE] = 1;
    if (pad.buttons & SCE_CTRL_SQUARE)
        current_pad[PAD_SQUARE] = 1;
    if (pad.buttons & SCE_CTRL_TRIANGLE)
        current_pad[PAD_TRIANGLE] = 1;

    int i;
    for (i = 0; i < PAD_N_BUTTONS; i++)
    {
        pressed_pad[i] = current_pad[i] & ~old_pad[i];
        hold_pad[i] = pressed_pad[i];
        if (current_pad[i])
        {
            hold_count[i]++;
            if (hold_count[i] >= 10)
            {
                hold_pad[i] = 1;
                hold_count[i] = 6;
            }
        }
        else
        {
            hold_count[i] = 0;
        }
    }
}

static void getAllLogs()
{
    int i, j, k;
    for (i = 0; i < 2; i++)
    {
        logfile[i].buf = readFromLogFile(i);
        if (logfile[i].buf != NULL)
        {
            logfile[i].pos = malloc(++logfile[i].rows * sizeof(int));
            if (logfile[i].pos == NULL)
                return;
            memset(logfile[i].pos, 0, logfile[i].rows * sizeof(int));

            for (k = 0, j = 0; j < logfile[i].buf->size; j++)
            {
                if (!k)
                {
                    logfile[i].pos[logfile[i].rows - 1] = j;
                    k = 1;
                }
                if (logfile[i].buf->ptr[j] == '\n')
                {
                    int *pos = malloc(++logfile[i].rows * sizeof(int));
                    if (pos == NULL)
                        return;
                    memcpy(pos, logfile[i].pos, (logfile[i].rows - 1) * sizeof(int));
                    pos[logfile[i].rows - 1] = 0;
                    free(logfile[i].pos);
                    logfile[i].pos = NULL;
                    logfile[i].pos = malloc(logfile[i].rows * sizeof(int));
                    if (logfile[i].pos == NULL)
                        return;
                    memcpy(logfile[i].pos, pos, logfile[i].rows * sizeof(int));
                    free(pos);
                    pos = NULL;
                    logfile[i].buf->ptr[j] = 0;
                    k = 0;
                }
                if (logfile[i].buf->ptr[j] == '\r')
                    logfile[i].buf->ptr[j] = 0;
                if (logfile[i].rows > 0xFFFFFFFE)
                    break;
            }
            logfile[i].ready = 1;
        }
    }
}

static void freeAllLogs()
{
    int i;
    for (i = 0; i < 2; i++)
    {
        if (logfile[i].ready)
        {
            free(logfile[i].buf);
            logfile[i].buf = NULL;
            free(logfile[i].pos);
            logfile[i].pos = NULL;
        }
    }
}

static void sortFileList()
{
    int i, j;
    fileliststruct temp;
    if (dListTotal < 2)
        return;
    for (j = dListTotal - 1; j > 0; j--)
    {
        for (i = 0; i < j; i++)
        {
            if (stricmp(filelist[i].filename, filelist[i + 1].filename) > 0)
            {
                temp = filelist[i];
                filelist[i] = filelist[i + 1];
                filelist[i + 1] = temp;
            }
        }
    }
}

static int getFileList(void)
{
    int i = 0;
    SceUID dp;
    SceIoDirent ds;

    dp = sceIoDopen(paksDir);

    while (sceIoDread(dp, &ds) > 0)
    {
        if (pak_is_supported(ds.d_name))
        {
            fileliststruct *copy = NULL;
            if (filelist == NULL)
                filelist = malloc(sizeof(fileliststruct));
            else
            {
                copy = malloc(i * sizeof(fileliststruct));
                memcpy(copy, filelist, i * sizeof(fileliststruct));
                free(filelist);
                filelist = malloc((i + 1) * sizeof(fileliststruct));
                memcpy(filelist, copy, i * sizeof(fileliststruct));
                free(copy);
                copy = NULL;
            }
            memset(&filelist[i], 0, sizeof(fileliststruct));
            strncpy(filelist[i].filename, ds.d_name, MAX_FILENAME_LEN);
            i++;
        }
    }
    sceIoDclose(dp);
    dListTotal = i;

    return i;
}

static void freeFileList()
{
    if (filelist)
    {
        vita2d_wait_rendering_done();

        int i;
        for (i = 0; i < dListTotal; i++)
        {
            if (filelist[i].preview)
                vita2d_free_texture(filelist[i].preview);
        }

        free(filelist);
        filelist = NULL;
    }
}

static void savePreviewPng(const char *filename, s_screen *screen, u8 *pal)
{
    int i, x, y;
    png_structp png_ptr;
    png_infop info_ptr;
    FILE *fp;
    u8 *line;

    fp = fopen(filename, "wb");
    if (!fp)
    {
        return;
    }
    png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr)
    {
        return;
    }
    info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr)
    {
        png_destroy_write_struct(&png_ptr, (png_infopp)NULL);
        fclose(fp);
        return;
    }
    png_init_io(png_ptr, fp);
    png_set_IHDR(png_ptr, info_ptr, screen->width, screen->height,
                 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png_ptr, info_ptr);
    line = (u8 *)malloc(screen->width * 3);

    for (y = 0; y < screen->height; y++)
    {
        for (i = 0, x = 0; x < screen->width; x++)
        {
            u32 color = screen->data[x + y * screen->width];
            u8 r = pal[color * 4];
            u8 g = pal[color * 4 + 1];
            u8 b = pal[color * 4 + 2];

            line[i++] = r;
            line[i++] = g;
            line[i++] = b;
        }
        png_write_row(png_ptr, line);
    }
    free(line);
    line = NULL;
    png_write_end(png_ptr, info_ptr);
    png_destroy_write_struct(&png_ptr, (png_infopp)NULL);
    fclose(fp);
}

static vita2d_texture *getPreview(char *filename)
{
    vita2d_texture *preview = NULL;
    s_screen *title = NULL;
    s_screen *scale = NULL;
    char previewPath[MAX_BUFFER_LEN];

    // Grab current path and filename
    getBasePath(packfile, filename, 1);

    snprintf(previewPath, MAX_BUFFER_LEN, "%s/%s", previewsDir, filename);
    char *ext = strrchr(previewPath, '.');
    if (ext++)
        strcpy(ext, "png");
    else
        strcat(previewPath, ".png");

    preview = vita2d_load_PNG_file(previewPath);
    if (preview)
        return preview;

    // Create & Load & Scale Image
    if (!loadscreen("data/bgs/title", packfile, NULL, PIXEL_x8, &title))
        return NULL;
    if ((scale = allocscreen(160, 120, title->pixelformat)) == NULL)
    {
        freescreen(&title);
        return NULL;
    }
    scalescreen(scale, title);

    preview = vita2d_create_empty_texture_format(scale->width, scale->height, SCE_GXM_TEXTURE_FORMAT_P8_1BGR);
    if (preview)
    {
        uint8_t *srcLine = scale->data;
        uint8_t *dstLine = vita2d_texture_get_datap(preview);
        unsigned int srcStride = scale->width;
        unsigned int dstStride = vita2d_texture_get_stride(preview);

        int i;
        for (i = 0; i < scale->height; i++)
        {
            memcpy(dstLine, srcLine, srcStride);
            dstLine += dstStride;
            srcLine += srcStride;
        }

        void *srcPalette = title->palette;
        void *dstPalette = vita2d_texture_get_palette(preview);
        memcpy(dstPalette, srcPalette, 4 * 256);
    }

    savePreviewPng(previewPath, scale, title->palette);

    // ScreenShots within Menu will be saved as "Menu"
    strncpy(packfile, "Menu.xxx", 128);
    freescreen(&title);
    freescreen(&scale);
    return preview;
}

static void refreshListPositon()
{
    if (dListFocusPosition > dListTotal - 1)
        dListFocusPosition = dListTotal - 1;
    if (dListFocusPosition < 0)
        dListFocusPosition = 0;

    dListTopPosition = dListFocusPosition - (dListMaxDisplay / 2);
    if (dListTopPosition > dListTotal - dListMaxDisplay)
        dListTopPosition = dListTotal - dListMaxDisplay;
    if (dListTopPosition < 0)
        dListTopPosition = 0;
}

static int PreviewThreadEntry(SceSize args, void *argp)
{
    int mFoucsPosition = -1;
    int i = 0, j = 0;

    for (i = 0; i < dListTotal && !bPreviewTheadStop; i++)
    {
        j = i;
        if (mFoucsPosition != dListFocusPosition)
        {
            mFoucsPosition = dListFocusPosition;
            if (!filelist[mFoucsPosition].preview)
            {
                j = mFoucsPosition;
                --i;
            }
        }
        if (!filelist[j].preview)
            filelist[j].preview = getPreview(filelist[j].filename);
    }

    PreviewThid = -1;
    sceKernelExitDeleteThread(0);
    return 0;
}

static int startPreviewThead()
{
    int ret = PreviewThid = sceKernelCreateThread("preview_thread", PreviewThreadEntry, 0x10000100, 0x20000, 0, 0, NULL);
    if (PreviewThid >= 0)
    {
        bPreviewTheadStop = 0;
        ret = sceKernelStartThread(PreviewThid, 0, NULL);
    }

    return ret;
}

static int finishPreviewThead()
{
    bPreviewTheadStop = 1;
    if (PreviewThid >= 0)
    {
        sceKernelWaitThreadEnd(PreviewThid, NULL, NULL);
        sceKernelDeleteThread(PreviewThid);
        PreviewThid = -1;
    }

    return 0;
}

static int ControlMenu()
{
    int status = -1;

    refreshInput();
    if (hold_pad[PAD_UP])
    {
        --dListFocusPosition;
        refreshListPositon();
    }
    else if (hold_pad[PAD_DOWN])
    {
        ++dListFocusPosition;
        refreshListPositon();
    }
    else if (hold_pad[PAD_LIFT])
    {
        dListFocusPosition -= dListMaxDisplay;
        refreshListPositon();
    }
    else if (hold_pad[PAD_RIGHT])
    {
        dListFocusPosition += dListMaxDisplay;
        refreshListPositon();
    }
    else if (pressed_pad[PAD_CROSS])
    {
        status = 1; // Start Engine!
    }
    else if (pressed_pad[PAD_SQUARE])
    {
        status = 3; // Show Logs!
    }

    return status;
}

static void initMenu()
{
    BgTexture = vita2d_load_PNG_buffer(openbor_menu_480x272_sony_png.data);
}

static void termMenu()
{
    if (BgTexture)
    {
        vita2d_wait_rendering_done();
        vita2d_free_texture(BgTexture);
        BgTexture = NULL;
    }
}

static void drawMenu()
{
    char *filename;
    char *extension;
    int pos = 0;
    int shift = 0;
    int colors = 0;
    vita2d_texture *preview = NULL;

    vita2d_start_drawing();
    vita2d_clear_screen();

    vita2d_draw_texture_scale(BgTexture, 0, 0, 2.0, 2.0);

    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(62, 66, 502, 476);

    // File list
    if (dListTotal > 0)
    {
        for (pos = 0; pos < dListMaxDisplay && pos + dListTopPosition < dListTotal; pos++)
        {
            shift = 0;
            colors = GRAY;
            filename = filelist[pos + dListTopPosition].filename;
            extension = strrchr(filename, '.');
            if (extension)
                *extension = '\0';

            if (pos + dListTopPosition == dListFocusPosition)
            {
                shift = 2;
                colors = RED;
            }

            printText(62 + shift, 66 + pos * 24, colors, 0, 0, "%s", filename);
            if (extension)
                *extension = '.';
        }
    }
    else
    {
        printText(62, 66, RED, 0, 0, "No Games In Paks Folder!");
    }

    vita2d_disable_clipping();

    // Preview
    if (dListTotal > 0)
    {
        preview = filelist[dListFocusPosition].preview;
        if (preview)
            vita2d_draw_texture_scale(preview, 572, 64, 320.f / vita2d_texture_get_width(preview), 240.f / vita2d_texture_get_height(preview));
        else
            printText(576, 282, RED, 0, 0, "No Preview Available!");
    }

    printText(52, 20, WHITE, 0, 0, "OpenBoR %s", VERSION);
    printText(784, 20, WHITE, 0, 0, __DATE__);
    printText(56, 500, WHITE, 0, 0, "View Logs");   // Square
    printText(300, 500, WHITE, 0, 0, "");           // Triangle
    printText(536, 500, WHITE, 0, 0, "");           // Circle
    printText(784, 500, WHITE, 0, 0, "Start Game"); // Cross
    printText(600, 350, BLACK, 0, 0, "www.chronocrash.com");
    printText(600, 370, BLACK, 0, 0, "www.senileteam.com");

#ifdef SPK_SUPPORTED
    printText(648, 382, DARK_RED, 0, 0, "SecurePAK Edition");
#endif

    vita2d_end_drawing();
    vita2d_swap_buffers();
}

static void drawLogs()
{
    int i = which_logfile, j, k, l, done = 0;

    while (!done)
    {
        vita2d_start_drawing();
        vita2d_clear_screen();

        refreshInput();
        printText(410, 3, RED, 0, 0, "Quit : Circle");
        if (pressed_pad[PAD_CIRCLE])
            done = 1;

        if (logfile[i].ready)
        {
            printText(5, 3, RED, 0, 0, "OpenBorLog.txt");

            if (hold_pad[PAD_UP])
                --logfile[i].line;
            if (hold_pad[PAD_DOWN])
                ++logfile[i].line;
            if (hold_pad[PAD_LIFT])
                logfile[i].line = 0;
            if (hold_pad[PAD_RIGHT])
                logfile[i].line = logfile[i].rows - (LOG_SCREEN_END - LOG_SCREEN_TOP);

            if (logfile[i].line > logfile[i].rows - (LOG_SCREEN_END - LOG_SCREEN_TOP) - 1)
                logfile[i].line = logfile[i].rows - (LOG_SCREEN_END - LOG_SCREEN_TOP) - 1;
            if (logfile[i].line < 0)
                logfile[i].line = 0;

            for (l = LOG_SCREEN_TOP, j = logfile[i].line; j < logfile[i].rows - 1; l++, j++)
            {
                if (l < LOG_SCREEN_END)
                {
                    char textpad[480] = {""};
                    for (k = 0; k < 480; k++)
                    {
                        if (!logfile[i].buf->ptr[logfile[i].pos[j] + k])
                            break;
                        textpad[k] = logfile[i].buf->ptr[logfile[i].pos[j] + k];
                    }
                    if (logfile[i].rows > 0xFFFF)
                        printText(5, l * 22, WHITE, 0, 0, "0x%08x:  %s", j, textpad);
                    else
                        printText(5, l * 22, WHITE, 0, 0, "0x%04x:  %s", j, textpad);
                }
                else
                    break;
            }
        }
        else if (i == SCRIPT_LOG)
            printText(5, 3, RED, 0, 0, "Log NOT Found: ScriptLog.txt");
        else
            printText(5, 3, RED, 0, 0, "Log NOT Found: OpenBorLog.txt");

        vita2d_end_drawing();
        vita2d_swap_buffers();
    }
    drawMenu();
}

static void loadFont()
{
    Font = vita2d_load_custom_pvf("app0:/resources/font.ttf", 18);
    LineHeight = vita2d_pvf_get_lineheight(Font);
}

static void freeFont()
{
    if (Font)
    {
        vita2d_free_pvf(Font);
        Font = NULL;
    }
}

void Menu()
{
    int done = 0;
    int ctrl = 0;

    getFileList();

    dListFocusPosition = 0;
    if (dListTotal != 1)
    {
        sortFileList();
        startPreviewThead();
        getAllLogs();
        loadFont();
        initMenu();
        pControl = ControlMenu;

        while (!done)
        {
            ctrl = Control();
            switch (ctrl)
            {
            case 1:
            case 2:
                done = 1;
                break;
            case 3:
                drawLogs();
                break;
            default:
                drawMenu(); // Always update to fix vita3k's bug!
                break;
            }
        }

        finishPreviewThead();
        freeAllLogs();
        termMenu();
        freeFont();
        if (ctrl == 2)
        {
            freeFileList();
            borExit(0);
        }
    }

    getBasePath(packfile, filelist[dListFocusPosition].filename, 1);
    freeFileList();
}
