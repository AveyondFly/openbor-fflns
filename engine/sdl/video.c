/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) 2004 - 2014 OpenBOR Team
 */
#if ANDROID

// CRxTRDude - changed the directory for neatness.
#include "android/jni/openbor/video.c"

#else

#include "sdlport.h"
#include "SDL2_framerate.h"

#include <math.h>
#include "types.h"
#include "video.h"
#include "vga.h"
#include "screen.h"
#include "opengl.h"
#include "savedata.h"
#include "gfxtypes.h"
#include "gfx.h"
#include "pngdec.h"
#include "videocommon.h"
#include "../resources/OpenBOR_Icon_32x32_png.h"

SDL_Window *window = NULL;
static SDL_Renderer *renderer = NULL;
static SDL_Texture *texture = NULL;

FPSmanager framerate_manager;

s_videomodes stored_videomodes;
yuv_video_mode stored_yuv_mode;
int yuv_mode = 0;
char windowTitle[MAX_LABEL_LEN] = {"OpenBOR"};
int stretch = 0;
int opengl = 0;				   // OpenGL backend currently in use?
int nativeWidth, nativeHeight; // monitor resolution used in fullscreen mode
int brightness = 0;
static int isWindowSizeChanged = 0;
static int lastDisplayWidth = 0;
static int lastDisplayHeight = 0;
static int displayWidth = 0;
static int displayHeight = 0;

void initSDL()
{
	SDL_DisplayMode video_info;
	int init_flags = SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER | SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC;

	/*#if EE_CURRENT_PLATFORM == EE_PLATFORM_WINDOWS
	   SDL_setenv("SDL_AUDIODRIVER", "directsound", true);
	#endif*/

	if (SDL_Init(init_flags) < 0)
	{
		printf("SDL Failed to Init!!!! (%s)\n", SDL_GetError());
		borExit(0);
	}
	SDL_ShowCursor(SDL_DISABLE);
	// atexit(SDL_Quit); //White Dragon: use SDL_Quit() into sdlport.c it's best practice!

#ifdef LOADGL
	if (SDL_GL_LoadLibrary(NULL) < 0)
	{
		printf("Warning: couldn't load OpenGL library (%s)\n", SDL_GetError());
	}
#endif

	SDL_GetCurrentDisplayMode(0, &video_info);
	nativeWidth = video_info.w;
	nativeHeight = video_info.h;
	printf("debug:nativeWidth, nativeHeight, bpp, Hz  %d, %d, %d, %d\n", nativeWidth, nativeHeight, SDL_BITSPERPIXEL(video_info.format), video_info.refresh_rate);

	SDL_initFramerate(&framerate_manager);
	SDL_setFramerate(&framerate_manager, 200);
}

void video_set_window_title(const char *title)
{
	if (window)
		SDL_SetWindowTitle(window, title);
	strncpy(windowTitle, title, sizeof(windowTitle) - 1);
}

void video_sdl_process_resize()
{
	int window_width = 0;
	int window_height = 0;

	SDL_GetWindowSize(window, &window_width, &window_height);

	if (stretch)
	{
		SDL_RenderSetLogicalSize(renderer, 0, 0);																// 先取消逻辑尺寸
		SDL_RenderSetScale(renderer, (float)window_width / displayWidth, (float)window_height / displayHeight); // 然后设置缩放
	}
	else
	{
		SDL_RenderSetScale(renderer, 1.0f, 1.0f);
		SDL_RenderSetLogicalSize(renderer, displayWidth, displayHeight);
	}
}

void video_process_resize()
{
	if (opengl)
		video_gl_process_resize();
	else
		video_sdl_process_resize();
}

static unsigned pixelformats[4] = {SDL_PIXELFORMAT_INDEX8, SDL_PIXELFORMAT_BGR565, SDL_PIXELFORMAT_BGR888, SDL_PIXELFORMAT_ABGR8888};

int SetVideoMode(int w, int h, int bpp, bool gl)
{
	static bool inited = false;
	static bool last_gl = false;
	static int last_x, last_y;
	static int last_w, last_h;
	int window_x = SDL_WINDOWPOS_UNDEFINED;
	int window_y = SDL_WINDOWPOS_UNDEFINED;
	int window_w = w;
	int window_h = h;

	int flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_INPUT_FOCUS;

	if (gl)
		flags |= SDL_WINDOW_OPENGL;
	if (savedata.fullscreen)
		flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

	// 已创建过窗口且video尺寸未变更时，使用旧window位置和大小
	if (window && lastDisplayWidth == displayWidth && lastDisplayHeight == displayHeight)
	{
		SDL_GetWindowPosition(window, &window_x, &window_y);
		SDL_GetWindowSize(window, &window_w, &window_h);
	}

	lastDisplayWidth = displayWidth;
	lastDisplayHeight = displayHeight;

	if (!inited)
	{
		last_x = SDL_WINDOWPOS_UNDEFINED;
		last_y = SDL_WINDOWPOS_UNDEFINED;
		last_w = w;
		last_h = h;
		inited = true;
	}
	if (window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP))
	{ // 保存非全屏时窗口位置和大小，用于退出全屏时的窗口还原
		SDL_GetWindowPosition(window, &last_x, &last_y);
		SDL_GetWindowSize(window, &last_w, &last_h);
	}

	if (window && last_gl != gl) // 渲染器变更
	{
		if (renderer)
		{
			SDL_DestroyRenderer(renderer);
			renderer = NULL;
		}

		SDL_DestroyWindow(window);
		window = NULL;
	}

	last_gl = gl;

	if (!window)
	{
		window = SDL_CreateWindow(windowTitle, window_x, window_y, window_w, window_h, flags);
		if (!window)
		{
			printf("Error: failed to create window: %s\n", SDL_GetError());
			return 0;
		}
		SDL_Surface *icon = (SDL_Surface *)pngToSurface((void *)openbor_icon_32x32_png.data);
		SDL_SetWindowIcon(window, icon);
		SDL_FreeSurface(icon);
	}

	if (savedata.fullscreen)
	{
		SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
	}
	else // 还原旧窗口化时的位置和大小
	{
#ifndef WIN // hiding and showing the window is problematic on Windows
		if (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP)
			SDL_HideWindow(window);
#endif
		SDL_SetWindowFullscreen(window, 0);
		SDL_SetWindowSize(window, last_w, last_h);
		SDL_SetWindowPosition(window, last_x, last_y);
		SDL_ShowWindow(window);
	}

	if (!gl && !renderer)
	{
		renderer = SDL_CreateRenderer(window, -1, 0);
		if (!renderer)
		{
			printf("Error: failed to create renderer: %s\n", SDL_GetError());
			return 0;
		}
	}

	return 1;
}

int video_set_mode(s_videomodes videomodes)
{
	stored_videomodes = videomodes;
	yuv_mode = 0;

	if (videomodes.hRes == 0 && videomodes.vRes == 0)
	{
		Term_Gfx();
		return 0;
	}

	videomodes = setupPreBlitProcessing(videomodes);

	displayWidth = videomodes.hRes;
	displayHeight = videomodes.vRes;

	// 8-bit color should be transparently converted to 32-bit
	assert(videomodes.pixel == 2 || videomodes.pixel == 4);

	// try OpenGL initialization first
	if (savedata.usegl && video_gl_set_mode(videomodes))
		return 1;
	else
		opengl = 0;

	if (!SetVideoMode(videomodes.hRes * videomodes.hScale,
					  videomodes.vRes * videomodes.vScale,
					  videomodes.pixel * 8, false))
	{
		return 0;
	}

	if (savedata.hwfilter ||
		(videomodes.hScale == 1 && videomodes.vScale == 1 && !savedata.fullscreen))
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
	else
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");

	if (texture)
		SDL_DestroyTexture(texture);
	texture = SDL_CreateTexture(renderer,
								pixelformats[videomodes.pixel - 1],
								SDL_TEXTUREACCESS_STREAMING,
								videomodes.hRes, videomodes.vRes);

	SDL_ShowCursor(SDL_DISABLE);
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	video_stretch(savedata.stretch);

	return 1;
}

void video_fullscreen_flip()
{
	int restore_yuv = yuv_mode;
	savedata.fullscreen ^= 1;
	if (window)
		video_set_mode(stored_videomodes);
	if (restore_yuv)
		video_setup_yuv_overlay(&stored_yuv_mode);
}

void video_poll_events(SDL_Event *ev)
{
	if (ev->type == SDL_WINDOWEVENT && ev->window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
	{
		isWindowSizeChanged = 1;
	}
}

void video_process_events()
{
	if (isWindowSizeChanged)
	{
		video_process_resize();
		isWindowSizeChanged = 0;
	}
}

void blit()
{
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);
	SDL_RenderCopy(renderer, texture, NULL, NULL);

	if (brightness > 0)
		SDL_SetRenderDrawColor(renderer, 255, 255, 255, brightness - 1);
	else if (brightness < 0)
		SDL_SetRenderDrawColor(renderer, 0, 0, 0, (-brightness) - 1);
	SDL_RenderFillRect(renderer, NULL);

	SDL_RenderPresent(renderer);
}

int video_copy_screen(s_screen *src)
{
	// do any needed scaling and color conversion
	s_videosurface *surface = getVideoSurface(src);

	if (opengl)
		return video_gl_copy_screen(surface);

	SDL_UpdateTexture(texture, NULL, surface->data, surface->pitch);
	blit();

#if WIN || LINUX
	SDL_framerateDelay(&framerate_manager);
#endif

	return 1;
}

void video_clearscreen()
{
	if (opengl)
	{
		video_gl_clearscreen();
		return;
	}

	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
	SDL_RenderClear(renderer);
	SDL_RenderPresent(renderer);
}

void video_stretch(int enable)
{
	stretch = enable;
	if (!window)
		return;

	if (opengl)
		video_gl_process_resize();
	else
		video_sdl_process_resize();
}

void video_set_color_correction(int gm, int br)
{
	brightness = br;
	if (opengl)
		video_gl_set_color_correction(gm, br);
}

int video_setup_yuv_overlay(const yuv_video_mode *mode)
{
	stored_yuv_mode = *mode;
	yuv_mode = 1;

	displayWidth = mode->display_width;
	displayHeight = mode->display_height;

	if (opengl)
		return video_gl_setup_yuv_overlay(mode);

	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
	if (texture)
		SDL_DestroyTexture(texture);
	texture = SDL_CreateTexture(renderer,
								SDL_PIXELFORMAT_YV12,
								SDL_TEXTUREACCESS_STREAMING,
								mode->width, mode->height);

	video_sdl_process_resize();
	return texture ? 1 : 0;
}

int video_prepare_yuv_frame(yuv_frame *src)
{
	if (opengl)
		return video_gl_prepare_yuv_frame(src);

	SDL_UpdateYUVTexture(texture, NULL, src->lum, stored_yuv_mode.width,
						 src->cr, stored_yuv_mode.width / 2, src->cb, stored_yuv_mode.width / 2);
	return 1;
}

int video_display_yuv_frame(void)
{
	if (opengl)
		return video_gl_display_yuv_frame();

	blit();
	return 1;
}

void vga_vwait(void)
{
	static int prevtick = 0;
	int now = SDL_GetTicks();
	int wait = 1000 / 60 - (now - prevtick);
	if (wait > 0)
		SDL_Delay(wait);
	else
		SDL_Delay(1);
	prevtick = now;
}

#endif
