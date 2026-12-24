/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: what the parts of DirectMusic share. All of it is one library, dmime.dll; the other names of DirectMusic lead there. */
#pragma once

#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <mmreg.h>
#include <dsound.h>
#include <dmusici.h>
#include <dmusicf.h>
#include <dmplugin.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

/* A second in the units of a reference time. */
#define SECOND 10000000LL

static inline BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* ---- things ---- */

/* Every object of the library starts as a thing: the table of its own interface, by which a program knows it, comes first. A thing that is
   read from a file also has the two interfaces that a loader uses. */
typedef struct thing thing;
typedef struct chunk chunk;

typedef struct {
	const CLSID *identity;
	/* The interfaces that the first table serves, ended by NULL. */
	const IID *const *faces;
	/* Reads the contents of a file; NULL for a thing that is not in files. */
	HRESULT (*load)(thing *self, const chunk *whole, IDirectMusicLoader *loader);
	void (*destroy)(thing *self);
	/* Other interfaces, without a reference added; may be NULL. */
	void *(*other)(thing *self, REFIID iid);
} kind;

struct thing {
	const void *table;
	IDirectMusicObject object;
	IPersistStream persist;
	LONG references;
	const kind *kind;
	DMUS_OBJECTDESC about;
};

/* A zeroed object of `size` bytes with one reference. */
void *new_thing(SIZE_T size, const kind *kind, const void *table);
HRESULT WINAPI thing_query(thing *self, REFIID iid, void **out);
ULONG WINAPI thing_reference(thing *self);
ULONG WINAPI thing_release(thing *self);
/* The object behind an interface when it is one of ours and of that kind; NULL otherwise. */
void *known(void *face, const kind *kind);
/* Hands an object to a program and gives up the caller's reference. */
HRESULT hand_out(void *made, REFIID iid, void **out);

/* The identity methods of a table, in the types of its interface. */
#define IDENTITY(iface) \
	(HRESULT (WINAPI *)(iface *, REFIID, void **))thing_query, (ULONG (WINAPI *)(iface *))thing_reference, (ULONG (WINAPI *)(iface *))thing_release

/* ---- files ---- */

/* A chunk of a file in memory; `type` is that of a RIFF or LIST chunk, whose `data` starts after it, and 0 otherwise. */
struct chunk {
	FOURCC name, type;
	const BYTE *data;
	DWORD size;
};

/* Reads the chunk at the start of bytes; FALSE when none is there. */
BOOL first_chunk(const BYTE *data, DWORD size, chunk *out);
/* Walks the chunks inside another one: `*at` starts as 0. */
BOOL next_chunk(const chunk *parent, DWORD *at, chunk *out);
/* The first chunk of a name inside another one; for a list, of the type `type`. */
BOOL find_chunk(const chunk *parent, FOURCC name, FOURCC type, chunk *out);
/* Copies a structure out of a chunk that may be shorter, as older files have them; the rest is zero. */
void read_struct(const chunk *from, void *out, DWORD size);
/* The items of a chunk that starts with the size of each: how many there are, with the size in `*step` and the first in `*items`. */
DWORD items_of(const chunk *from, DWORD *step, const BYTE **items);
/* Fills what a file says about itself. */
void read_about(const chunk *whole, DMUS_OBJECTDESC *about);
void read_text(const chunk *from, WCHAR *out, DWORD size);

/* A stream over bytes that it copies, which knows the loader that reads through it. */
HRESULT new_stream(const BYTE *data, DWORD size, IDirectMusicLoader *loader, IStream **out);
/* The object that a DMRF list names, from the loader. */
HRESULT load_reference(const chunk *list, IDirectMusicLoader *loader, REFIID iid, void **out);

/* ---- sounds ---- */
