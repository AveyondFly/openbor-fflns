/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * Licensed under a BSD-style license, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) 2004 - 2017 OpenBOR Team
 */

#include <stdlib.h>
#include <string.h>

#include "libvita2d/include/vita2d.h"
#include <lcd3x_v.h>
#include <lcd3x_f.h>
#include <texture_v.h>
#include <texture_f.h>
#include <advanced_aa_v.h>
#include <advanced_aa_f.h>
#include <scale2x_f.h>
#include <scale2x_v.h>
#include <sharp_bilinear_f.h>
#include <sharp_bilinear_v.h>
#include <sharp_bilinear_simple_f.h>
#include <sharp_bilinear_simple_v.h>

#include <source/gamelib/types.h>
#include <source/savedata.h>
#include "globals.h"
#include "video.h"

static bool videoInited = false;
static vita2d_shader *videoShaders[5] = {0};
static unsigned char videoPalette[4 * 256] = {0};
static vita2d_texture *videoTextures[2] = {0};
static int videoGamma = 0;
static int videoBrightness = 0;

static void set_palette()
{
    if (!videoTextures[0] || !videoTextures[1])
        return;

    uint32_t *texturePalette0 = (uint32_t *)vita2d_texture_get_palette(videoTextures[0]);
    uint32_t *texturePalette1 = (uint32_t *)vita2d_texture_get_palette(videoTextures[1]);
    if (!texturePalette0 || !texturePalette1)
        return;

    int i;
    for (i = 0; i < 256; i++)
    {
        texturePalette0[i] = texturePalette1[i] = videoPalette[i];
    }
}

void video_init(void)
{
    if (videoInited)
        return;

    vita2d_init();
    vita2d_set_vblank_wait(1);
    // vita2d_texture_set_alloc_memblock_type(SCE_KERNEL_MEMBLOCK_TYPE_USER_RW);

    memset(videoPalette, 0, sizeof(videoPalette));

    // texture
    videoShaders[0] = vita2d_create_shader((SceGxmProgram *)texture_v, (SceGxmProgram *)texture_f);
    // lcd3x
    videoShaders[1] = vita2d_create_shader((SceGxmProgram *)lcd3x_v, (SceGxmProgram *)lcd3x_f);
    // sharp + scanlines
    videoShaders[2] = vita2d_create_shader((SceGxmProgram *)sharp_bilinear_v, (SceGxmProgram *)sharp_bilinear_f);
    // sharp
    videoShaders[3] = vita2d_create_shader((SceGxmProgram *)sharp_bilinear_simple_v, (SceGxmProgram *)sharp_bilinear_simple_f);
    // advanced aa
    videoShaders[4] = vita2d_create_shader((SceGxmProgram *)advanced_aa_v, (SceGxmProgram *)advanced_aa_f);

    videoInited = true;
}

void video_exit(void)
{
    if (videoInited)
    {
        // wait for the GPU to finish rendering so we can free everything
        vita2d_fini();

        if (videoTextures[0])
            vita2d_free_texture(videoTextures[0]);
        if (videoTextures[1])
            vita2d_free_texture(videoTextures[1]);
        videoTextures[0] = videoTextures[1] = NULL;

        for (int i = 0; i < 5; i++)
        {
            if (videoShaders[i])
                vita2d_free_shader(videoShaders[i]);
            videoShaders[i] = NULL;
        }

        videoInited = false;
    }
}

int video_set_mode(s_videomodes videomodes)
{
    // wait for rendering to finish before freeing textures; otherwise the GPU will hang
    vita2d_wait_rendering_done();

    // free existing textures
    if (videoTextures[0])
        vita2d_free_texture(videoTextures[0]);
    if (videoTextures[1])
        vita2d_free_texture(videoTextures[1]);
    videoTextures[0] = videoTextures[1] = NULL;

    // clear the screen
    video_clearscreen();

    if (videomodes.hRes == 0 && videomodes.vRes == 0)
        return 1;

    // determine texture format
    SceGxmTextureFormat format = SCE_GXM_TEXTURE_FORMAT_X8U8U8U8_1BGR;
    switch (videomodes.pixel)
    {
    case 1:
        format = SCE_GXM_TEXTURE_FORMAT_P8_1BGR;
        break;
    case 2:
        format = SCE_GXM_TEXTURE_FORMAT_U5U6U5_BGR;
        break;
    case 4:
        format = SCE_GXM_TEXTURE_FORMAT_X8U8U8U8_1BGR;
        break;
    default:
        printf("ERROR: unknown texture format!\n");
    }

    // init the textures
    videoTextures[0] = vita2d_create_empty_texture_format(videomodes.hRes, videomodes.vRes, format);
    videoTextures[1] = vita2d_create_empty_texture_format(videomodes.hRes, videomodes.vRes, format);

    // set texture palette for 8-bit color mode
    if (videomodes.pixel == 1)
    {
        set_palette();
    }

    return 1;
}

void vita2d_draw_texture_with_shader(const vita2d_shader *shader, const vita2d_texture *texture,
                                     int x, int y, float x_scale, float y_scale)
{
    vita2d_texture_set_program(shader->vertexProgram, shader->fragmentProgram);
    vita2d_texture_set_wvp(shader->wvpParam);
    vita2d_texture_set_vertexInput(&shader->vertexInput);
    vita2d_texture_set_fragmentInput(&shader->fragmentInput);
    vita2d_draw_texture_scale(texture, x, y, x_scale, y_scale);
}

int video_copy_screen(s_screen *screen)
{
    static int whichTexture = 0;

    vita2d_texture *targetTexture = videoTextures[whichTexture];
    void *texData = vita2d_texture_get_datap(targetTexture);
    unsigned int texWidth = vita2d_texture_get_width(targetTexture);
    unsigned int texHeight = vita2d_texture_get_height(targetTexture);
    unsigned int texStride = vita2d_texture_get_stride(targetTexture);
    unsigned int srcStride = screen->width * pixelbytes[screen->pixelformat];

    if (texStride == srcStride)
    {
        memcpy(texData, screen->data, texStride * texHeight);
    }
    else
    {
        uint8_t *srcLine = screen->data;
        uint8_t *dstLine = vita2d_texture_get_datap(targetTexture);
        int i;
        for (i = 0; i < texHeight; i++)
        {
            memcpy(dstLine, srcLine, srcStride);
            dstLine += texStride;
            srcLine += srcStride;
        }
    }

    unsigned int renderWidth, renderHeight;

    if (savedata.stretch)
    {
        renderWidth = 960;
        renderHeight = 544;
    }
    else
    {
        float ratio = texWidth / (float)texHeight;
        renderHeight = 544;
        renderWidth = renderHeight * ratio;
        if (renderWidth > 960)
        {
            renderWidth = 960;
            renderHeight = renderWidth / ratio;
        }
    }

    int xOffset = (960 - renderWidth) / 2;
    int yOffset = (544 - renderHeight) / 2;
    float xScale = renderWidth / (float)texWidth;
    float yScale = renderHeight / (float)texHeight;

    // set filtering mode
    SceGxmTextureFilter filter = savedata.hwfilter ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT;
    vita2d_texture_set_filters(targetTexture, filter, filter);

    vita2d_start_drawing();
    vita2d_clear_screen();

    vita2d_draw_texture_with_shader(videoShaders[savedata.shader], targetTexture, xOffset, yOffset, xScale, yScale);

    vita2d_end_drawing();
    vita2d_swap_buffers();

    whichTexture = !whichTexture;

    return 1;
}

void video_set_color_correction(int gamma, int brightness)
{
    videoGamma = gamma;
    videoBrightness = brightness;
}

void video_clearscreen(void)
{
    vita2d_start_drawing();
    vita2d_clear_screen();
    vita2d_end_drawing();
    vita2d_swap_buffers();
}

void vga_setpalette(unsigned char *pal)
{
    int i;
    for (i = 0; i < 256; i++)
    {
        videoPalette[i] = ((pal[i * 3]) | ((pal[i * 3 + 1]) << 8) | ((pal[i * 3 + 2]) << 16));
    }
    set_palette();
}

// no-op because this function is a useless DOS artifact
void vga_vwait(void)
{
}
