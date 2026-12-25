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

struct surface {
	face faces[FACE_COUNT], gamma, textures[2];
	/* The faces held, and the surfaces and other objects that keep this one. */
	LONG held, changes;
	BOOL emptied;
	/* The version of the interface it was made through. */
	int version;
	draw *owner;
	surface *next, *previous, *root;
	DDSURFACEDESC2 about;
	pixels store;
	attachment *attached;
	/* The next of the ring of surfaces that flip, on the front one. */
	surface *back;
	palette *colors;
	clipper *clip;
	/* The device context a program has, and the pixels it draws on when those of the surface are not GDI's. */
	HDC dc;
	pixels lent;
	RECT locked[LOCKS];
	BOOL read_only[LOCKS];
	int locked_count;
	/* The sides of a cube this is the first of, and which side this one is. */
	DWORD sides;
	int side;
	/* The card's texture of this surface and of what hangs on it, and what it was made from. */
	image *texture;
	LONG texels_sent, sent_change;
	const palette *sent_palette;
	DDCOLORKEY sent_key;
	BOOL shown_key;
	private_data *data;
	DWORD priority, lod;
	DDGAMMARAMP *curves;
	BOOL lost;
};

HRESULT create_surface(draw *owner, const DDSURFACEDESC2 *about, int version, void **out);
HRESULT duplicate_surface(surface *from, int version, void **out);
HRESULT each_surface(draw *owner, int version, DWORD flags, const DDSURFACEDESC2 *like, void *context, LPDDENUMSURFACESCALLBACK7 tell);
HRESULT restore_surface(surface *self);
/* The primary surface is of the mode the screen had: it has to be restored in the new one. */
void lose_primary(draw *owner);
surface *surface_of(void *face);
void *surface_face(surface *from, int version);
void keep_surface(surface *from);
void drop_surface(surface *from);
LONG release_face(face *from);
void set_faces(surface *made);
HRESULT lock_surface(surface *self, const RECT *part, int version, DDSURFACEDESC2 *out, DWORD flags);
HRESULT unlock_surface(surface *self, const void *what, int version);
HRESULT copy_surface(surface *to, const RECT *target, surface *from, const RECT *source, DWORD flags, const DDBLTFX *effects);
HRESULT copy_fast(surface *to, DWORD x, DWORD y, surface *from, const RECT *source, DWORD flags);
HRESULT begin_dc(surface *self, HDC *out);
void end_dc(surface *self);
HRESULT flip_surface(surface *front, surface *target, DWORD flags);
HRESULT attach(surface *to, surface *what, int version, BOOL own);
HRESULT tell_surface(surface *what, int version, void *context, LPDDENUMSURFACESCALLBACK7 tell);
/* Copies a part of the primary surface to the screen, all of it for none. */
void show_surface(surface *from, const RECT *part);
void widen_description(const DDSURFACEDESC *from, DDSURFACEDESC2 *to);
void narrow_description(const DDSURFACEDESC2 *from, DDSURFACEDESC *to);

/* ---- surfaces on the card ---- */

card *open_card(draw *owner);
BOOL drawn_on_card(const surface *what);
/* The next smaller picture of a texture. */
surface *next_level(const surface *level);
image *target_of(surface *what, BOOL fresh);
void drawn(surface *what);
void fetch(surface *what);
image *texture_of(surface *top, BOOL keyed);
BOOL copy_on_card(surface *to, const RECT *target, const RECT *part, surface *from, const RECT *source, const copy_rule *rule);
void forget_card(surface *what);

#ifndef DDSGR_CALIBRATE
#define DDSGR_CALIBRATE 1
#endif

/* ---- the object itself ---- */

struct draw {
	face faces[FACE_COUNT];
	/* The versions of Direct3D's object, and the device the card is set for. */
	face spaces[4];
	struct device *drawing;
	/* The versions held, whose end gives the screen back, and those with the surfaces, which keep the block. */
	LONG held, kept;
	HWND window, own_window;
	DWORD level;
	BOOL leveled;
	/* The mode this object gave the screen, and what its window was before it filled the screen. */
	BOOL changed;
	DWORD depth;
	BOOL filled;
	LONG_PTR style, more_style;
	RECT place;
	surface *surfaces, *primary;
	/* When the last picture was shown, in refreshes of the screen. */
	LONGLONG shown;
	/* The graphics card, once Direct3D is asked for, and whether the window shows its pictures. */
	card *card;
	BOOL by_card;
	draw *next;
	/* Made by the function that knows the seventh version alone, whose object has no older Direct3D. */
	BOOL modern;
};

HRESULT make_draw(int version, void **out);
draw *draw_of(void *face);
void *draw_face(draw *from, int version);
void *hold_draw_face(draw *from, face *out);
LONG release_draw_face(face *from);
void keep_draw(draw *from);
void unkeep_draw(draw *from);
/* The surface a device context is of, looked for in every object of the program. */
surface *surface_of_dc(draw *only, HDC dc);
HRESULT draw_as(draw *from, REFIID iid, void **out);

/* Enough for every program of that time, and few enough to count in a signed number. */
enum { video_memory = 256 << 20 };

void screen_format(const draw *from, DDPIXELFORMAT *out);
HRESULT current_mode(const draw *from, DDSURFACEDESC2 *out);
HRESULT each_mode(DWORD flags, const DDSURFACEDESC2 *filter, HRESULT (*tell)(void *context, DDSURFACEDESC2 *mode), void *context);
HRESULT set_mode(draw *self, DWORD width, DWORD height, DWORD depth, DWORD rate, DWORD flags);
HRESULT restore_mode(draw *self);
HRESULT set_level(draw *self, HWND window, DWORD flags);
void leave_level(draw *self);
LONGLONG refreshes(int *gone);
void wait_refresh(LONGLONG after);
