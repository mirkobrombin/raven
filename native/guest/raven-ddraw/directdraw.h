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

/* The memory of a surface. It is one of GDI's bitmaps when the surface can be drawn on with GDI, so that a device context needs no copy. Flipping
 * hands these blocks round between the surfaces of a chain. */
typedef struct {
	BYTE *bits;
	HBITMAP bitmap;
	HDC dc;
	BOOL owned;
	int pitch, size;
	/* How many surfaces have this memory besides this one. */
	LONG *shared;
	/* The palette and its change the bitmap's colour table was made for. */
	const palette *table;
	LONG table_change;
	BOOL tinted;
	/* The copy on the card that Direct3D draws on, whether it is the newer one, and which writing of the program it was last given. */
	image *target;
	BOOL ahead;
	LONG written, sent;
} pixels;

typedef struct {
	const BYTE *bits;
	int pitch, width, height;
	const DDPIXELFORMAT *format;
} picture;

typedef struct {
	/* Pixels of the source, or of the target, that are left out or alone drawn on; the lowest and highest value. */
	BOOL by_source, by_target;
	DDCOLORKEY source, target;
	BOOL mirror, flip;
} copy_rule;

int format_bits(const DDPIXELFORMAT *format);
BOOL known_format(const DDPIXELFORMAT *format);
BOOL same_format(const DDPIXELFORMAT *a, const DDPIXELFORMAT *b);
int block_bytes(const DDPIXELFORMAT *format);
HRESULT make_pixels(pixels *out, const DDPIXELFORMAT *format, int width, int height, BOOL drawable);
HRESULT share_pixels(pixels *out, pixels *from);
void drop_pixels(pixels *from);
void copy_pixels(const picture *to, const RECT *target, const picture *from, const RECT *source, const RECT *part, const copy_rule *rule);
void fill_pixels(const picture *to, const RECT *part, DWORD value, DWORD mask);

DWORD wide_color(const DDPIXELFORMAT *format, const palette *colors, DWORD value);
/* As 32-bit colours; those in the key become 0. */
void widen_pixels(const picture *from, const palette *colors, const DDCOLORKEY *key, DWORD *out, int pitch);
void narrow_pixels(const DWORD *in, int pitch, const picture *to);

/* ---- surfaces ---- */

typedef struct attachment {
	struct attachment *next;
	surface *what;
	/* The version of the interface it was attached by, which stays held. */
	int version;
	/* Made with the surface it hangs on, and gone with it. */
	BOOL own;
} attachment;

typedef struct private_data {
	struct private_data *next;
	GUID tag;
	DWORD flags, size;
	DWORD change;
	BYTE data[];
} private_data;

enum { LOCKS = 16 };
