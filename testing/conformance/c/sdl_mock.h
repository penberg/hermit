#ifndef SDL_MOCK_H
#define SDL_MOCK_H

#include <stdbool.h>
#include <stdint.h>

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef int32_t Sint32;

#define MOCK_INIT_VIDEO 0x00000020u
#define MOCK_INIT_AUDIO 0x00000010u
#define MOCK_WINDOWPOS_CENTERED_DISPLAY(X) (0x2FFF0000u | (X))
#define MOCK_WINDOWPOS_CENTERED MOCK_WINDOWPOS_CENTERED_DISPLAY(0)
#define MOCK_WINDOW_SHOWN 0x00000004u
#define MOCK_HINT_RENDER "MOCK_RENDER_SCALE_QUALITY"

typedef struct Mock_Window Mock_Window;
typedef struct Mock_Texture Mock_Texture;

typedef struct Mock_Rect {
	int x;
	int y;
	int w;
	int h;
} Mock_Rect;

typedef enum {
	MOCK_QUIT = 0x100,
	MOCK_KEYDOWN = 0x300,
	MOCK_KEYUP = 0x301,
} Mock_EventType;

typedef enum {
	MOCK_SCANCODE_UNKNOWN = 0,
	MOCK_SCANCODE_W = 26,
	MOCK_SCANCODE_ESCAPE = 41,
} Mock_Scancode;

typedef struct Mock_Keysym {
	Mock_Scancode scancode;
	Sint32 sym;
	Uint16 mod;
	Uint32 unused;
} Mock_Keysym;

typedef struct Mock_KeyboardEvent {
	Uint32 type;
	Uint8 state;
	Uint8 repeat;
	Mock_Keysym keysym;
} Mock_KeyboardEvent;

typedef union Mock_Event {
	Uint32 type;
	Mock_KeyboardEvent key;
	Uint8 padding[56];
} Mock_Event;

typedef void (*Mock_AudioCallback)(void *userdata, Uint8 *stream, int len);

typedef struct Mock_AudioSpec {
	int freq;
	Uint16 format;
	Uint8 channels;
	Mock_AudioCallback callback;
	void *userdata;
} Mock_AudioSpec;

int Mock_Init(Uint32 flags);
void Mock_Quit(void);
const char *Mock_GetError(void);
bool Mock_IsInitialized(void);
Mock_Window *Mock_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags);
void Mock_DestroyWindow(Mock_Window *win);
Mock_Texture *Mock_CreateTexture(Mock_Window *win, int w, int h);
void Mock_DestroyTexture(Mock_Texture *tex);
int Mock_UpdateTexture(Mock_Texture *tex, const Mock_Rect *rect, const void *pixels, int pitch);
Uint32 Mock_ReadPixel(Mock_Texture *tex, int idx);
int Mock_PollEvent(Mock_Event *event);
int Mock_OpenAudio(const Mock_AudioSpec *desired);

#endif
