/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of mfmediaengine.dll share. */
#ifndef RAVEN_MEDIAENGINE_H
#define RAVEN_MEDIAENGINE_H

#define COBJMACROS
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <mfplay.h>

#define EXPORT __declspec(dllexport)

/* The last picture of the film, and where it is shown. */
typedef struct {
	CRITICAL_SECTION guard;
	/* Rows from the top, blue first, four bytes to a pixel. */
	BYTE *pixels;
	UINT32 width, height, room;
	/* The width at which its pixels are square. */
	UINT32 shown;
	BOOL alpha, any, fresh;
	LONGLONG time;
	HWND window;
	MFVideoNormalizedRect part;
	RECT place;
	BOOL placed;
	MFARGB border;
	DWORD count;
} canvas;

void make_canvas(canvas *self, HWND window, BOOL alpha);
void free_canvas(canvas *self);
/* A film of another size; the picture of the one before goes. */
HRESULT size_canvas(canvas *self, UINT32 width, UINT32 height, UINT32 shown);
void put_picture(canvas *self, const BYTE *pixels, DWORD size, LONGLONG time);
void paint_canvas(canvas *self);
HRESULT place_canvas(canvas *self, const MFVideoNormalizedRect *part, const RECT *place, const MFARGB *border);
HRESULT copy_picture(canvas *self, IUnknown *surface, const MFVideoNormalizedRect *part, const RECT *place, const MFARGB *border);

/* What the engine's thread is asked for, in turn. */
typedef enum { DO_LOAD, DO_PLAY, DO_PAUSE, DO_SEEK, DO_RATE, DO_PICTURE, DO_TELL, DO_HEAR } deed;

typedef struct job {
	struct job *next;
	deed what;
	DWORD number;
	DWORD_PTR first;
	DWORD second;
} job;

typedef struct {
	IMFMediaEngineEx face;
	IMFPMediaPlayerCallback listener;
	IMFSampleGrabberSinkCallback taker;
	/* Those of the program, and those of everything else. */
	LONG references, uses;
	CRITICAL_SECTION guard;
	HANDLE bell, closing;
	job *jobs, *last;
	BOOL shut;
	IMFMediaEngineNotify *callback;
	IMFMediaEngineExtension *extension;
	IMFPMediaPlayer *player;
	IMFPMediaItem *item;
	DWORD flags;
	BOOL shows;
	/* What is to be played. */
	BSTR url;
	IMFByteStream *stream;
	IMFMediaEngineSrcElements *choices;
	/* As a program sees it. */
	USHORT network, ready;
	MF_MEDIA_ENGINE_ERR error;
	HRESULT cause;
	MF_MEDIA_ENGINE_PRELOAD preload;
	BOOL paused, ended, seeking, loop, autoplay, muted, has_video, has_audio, ticks;
	UINT32 category, role;
	double rate, usual_rate, volume, balance, length, marker;
	/* Where the film stands while it does not run. */
	double still, frame;
	canvas picture;
	/* A film that stands shows the picture of its place: the player runs without sound until that picture is there, and those it still gives
	 * before it has paused are not shown (settled). */
	BOOL priming, primed, waiting, landed, stepping, settled;
	LONGLONG target;
} engine;

HRESULT make_engine(DWORD flags, IMFAttributes *attributes, IMFMediaEngine **out);
HRESULT make_range(IMFMediaTimeRange **out);
HRESULT make_error(IMFMediaError **out);

/* An engine stays in memory while its thread, its player or a sink needs it, after the program let it go. */
void hold_engine(engine *self);
void leave_engine(engine *self);
BOOL ask(engine *self, deed what, DWORD number, DWORD_PTR first, DWORD second);
/* The thread an engine works on, and the callbacks through which the player and the sink reach it. */
DWORD WINAPI work(void *parameter);
extern IMFPMediaPlayerCallbackVtbl listener_table;
extern IMFSampleGrabberSinkCallbackVtbl taker_table;
double place_now(engine *self);

void *grab(SIZE_T size);
void drop(void *memory);

#endif
