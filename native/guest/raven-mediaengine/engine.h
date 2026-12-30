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

void *grab(SIZE_T size);
void drop(void *memory);

#endif
