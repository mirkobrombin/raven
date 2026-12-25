/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * DirectDraw as programs before Direct3D 8 draw with it. A surface is a block of memory that programs lock, copy between and hand to GDI; the
 * one on the screen is copied to the program's window whenever it changes. */
#pragma once
#define COBJMACROS
#include <stddef.h>
#include <windows.h>
#include <ddraw.h>
#include "card.h"

#define EXPORT __declspec(dllexport)

/* The versions of an interface, in the order of their number. Each is counted by itself, and the object lives while one of them is held. */
enum { FACE_1, FACE_2, FACE_3, FACE_4, FACE_7, FACE_COUNT };

typedef struct draw draw;
typedef struct surface surface;
typedef struct palette palette;
typedef struct clipper clipper;

typedef struct {
	const void *table;
	void *owner;
	LONG held;
	int version;
} face;

/* The lock around everything: programs draw from several threads, and Windows takes one lock for the library too. */
extern CRITICAL_SECTION whole;
#define ENTER EnterCriticalSection(&whole)
#define LEAVE LeaveCriticalSection(&whole)
#define ANSWER(value) \
	do { \
		const HRESULT answer = (value); \
		LEAVE; \
		return answer; \
	} while (0)

void *grab(SIZE_T size);
void release(void *block);

/* ---- palettes ---- */

struct palette {
	IDirectDrawPalette face;
	LONG held;
	DWORD caps;
	int count;
	PALETTEENTRY entries[256];
	/* Counts the changes, for those who keep a table made from the entries. */
	LONG changes;
	/* The surface on the screen that is shown in these colours. */
	surface *screen;
};

HRESULT make_palette(DWORD flags, const PALETTEENTRY *entries, IDirectDrawPalette **out);
palette *palette_of(IDirectDrawPalette *face);
void palette_colors(const palette *from, RGBQUAD *out);

/* ---- clippers ---- */

struct clipper {
	IDirectDrawClipper face;
	LONG held;
	HWND window;
	/* The list of a program, or none; a window's own is asked for whenever it is needed. */
	RGNDATA *list;
	/* A list was set since the last one was read. */
	BOOL changed;
};

HRESULT make_clipper(DWORD flags, IDirectDrawClipper **out);
clipper *clipper_of(IDirectDrawClipper *face);
/* The parts of `within` that may be drawn, which the caller releases; null when the clipper has no list. */
RGNDATA *clipper_list(const clipper *from, const RECT *within);

/* ---- pixels ---- */
