#include "sdl_mock.h"

#include <stdlib.h>
#include <string.h>

struct Mock_Window {
	int w;
	int h;
	Uint32 flags;
};

struct Mock_Texture {
	int w;
	int h;
	Uint32 *pixels;
};

static bool g_initialized = false;
static int g_event_step = 0;

int Mock_Init(Uint32 flags)
{
	if ((flags & MOCK_INIT_VIDEO) == 0) {
		return -1;
	}
	g_initialized = true;
	g_event_step = 0;
	return 0;
}

void Mock_Quit(void)
{
	g_initialized = false;
}

const char *Mock_GetError(void)
{
	return "mock ok";
}

bool Mock_IsInitialized(void)
{
	return g_initialized;
}

Mock_Window *Mock_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags)
{
	if (!title || strcmp(title, "Hermit Doom") != 0) {
		return NULL;
	}
	if ((Uint32)x != MOCK_WINDOWPOS_CENTERED || (Uint32)y != MOCK_WINDOWPOS_CENTERED) {
		return NULL;
	}
	Mock_Window *win = malloc(sizeof(*win));
	if (!win) {
		return NULL;
	}
	win->w = w;
	win->h = h;
	win->flags = flags;
	return win;
}

void Mock_DestroyWindow(Mock_Window *win)
{
	free(win);
}

Mock_Texture *Mock_CreateTexture(Mock_Window *win, int w, int h)
{
	if (!win || w <= 0 || h <= 0) {
		return NULL;
	}
	Mock_Texture *tex = malloc(sizeof(*tex));
	if (!tex) {
		return NULL;
	}
	tex->w = w;
	tex->h = h;
	tex->pixels = calloc((size_t)(w * h), sizeof(Uint32));
	return tex;
}

void Mock_DestroyTexture(Mock_Texture *tex)
{
	if (tex) {
		free(tex->pixels);
		free(tex);
	}
}

int Mock_UpdateTexture(Mock_Texture *tex, const Mock_Rect *rect, const void *pixels, int pitch)
{
	if (!tex || !pixels || pitch != tex->w * 4) {
		return -1;
	}
	int count = rect ? (rect->w * rect->h) : (tex->w * tex->h);
	if (count > tex->w * tex->h) {
		count = tex->w * tex->h;
	}
	memcpy(tex->pixels, pixels, (size_t)count * sizeof(Uint32));
	return 0;
}

Uint32 Mock_ReadPixel(Mock_Texture *tex, int idx)
{
	return tex->pixels[idx];
}

int Mock_PollEvent(Mock_Event *event)
{
	if (!event) {
		return 0;
	}
	memset(event, 0, sizeof(*event));
	if (g_event_step == 0) {
		g_event_step++;
		event->type = MOCK_KEYDOWN;
		event->key.type = MOCK_KEYDOWN;
		event->key.state = 1;
		event->key.repeat = 0;
		event->key.keysym.scancode = MOCK_SCANCODE_ESCAPE;
		event->key.keysym.sym = 27;
		return 1;
	}
	if (g_event_step == 1) {
		g_event_step++;
		event->type = MOCK_QUIT;
		return 1;
	}
	return 0;
}

int Mock_OpenAudio(const Mock_AudioSpec *desired)
{
	if (!desired || desired->freq != 44100 || desired->channels != 2 || desired->callback != NULL) {
		return -1;
	}
	return 1;
}
