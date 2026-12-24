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

/* The sound of a wave, as 16-bit samples. */
typedef struct {
	LONG references;
	UINT rate, channels, frames;
	/* The part that is played again and again while a note is held; none with a length of 0. */
	UINT loop_start, loop_length;
	/* How a DLS collection wants it played, unless a region says otherwise. */
	BYTE unity;
	short tune;
	float gain;
	short *samples;
} sound;

typedef struct {
	/* Seconds, and a part of the full level for the sustain. */
	float attack, decay, sustain, release;
	/* -1 to 1. */
	float pan;
} shape;

typedef struct {
	BYTE low, high, softest, loudest, unity;
	short tune;
	/* Notes of a group cut each other off; 0 is none. */
	WORD group;
	float gain;
	UINT loop_start, loop_length;
	shape shape;
	sound *sound;
} region;

typedef struct {
	LONG references;
	DWORD patch, count;
	WCHAR name[DMUS_MAX_NAME];
	region regions[];
} instrument;

sound *read_sound(const chunk *wave);
void drop_sound(sound *sound);
void drop_instrument(instrument *instrument);

/* 2 to the power of a number. */
float power_of_two(float value);

/* What plays the messages of the channels, sixteen to a group, into one stream of stereo sound. */
typedef struct engine engine;

typedef struct {
	REFERENCE_TIME time;
	sound *sound;
	/* The first frame, and how many are played. */
	UINT from, frames;
	float gain, pitch;
	BOOL loops;
	/* What stops it later. */
	DWORD name;
} wave_start;

engine *new_engine(UINT rate);
void drop_engine(engine *self);
/* Queues a message of a channel group, 1 being the first, for a time; a time that is over means now. */
void engine_message(engine *self, REFERENCE_TIME time, DWORD group, DWORD message);
void engine_exclusive(engine *self, REFERENCE_TIME time, DWORD group, const BYTE *data, DWORD size);
void engine_wave(engine *self, DWORD group, DWORD channel, const wave_start *start);
void engine_stop_wave(engine *self, REFERENCE_TIME time, DWORD name);
/* Adds or takes away the instrument that a patch means. */
BOOL engine_download(engine *self, instrument *instrument, DWORD patch);
void engine_unload(engine *self, DWORD patch, const instrument *instrument);
void engine_volume(engine *self, float gain, float seconds);
void engine_silence(engine *self);
/* Renders frames of 16-bit stereo, or mono, that are heard from `time` on. */
void engine_render(engine *self, short *out, UINT frames, UINT channels, REFERENCE_TIME time);
UINT engine_voices(engine *self);

/* The time of the clock that everything follows. */
REFERENCE_TIME clock_now(void);
IReferenceClock *the_clock(void);

/* ---- the objects ---- */

/* A port plays through a buffer of DirectSound of its own; `three` makes it one with a place in the room. */
HRESULT new_port(IDirectSound *output, const DMUS_PORTPARAMS *params, BOOL three, IDirectMusicPort **out);
engine *engine_of(IDirectMusicPort *port);
IDirectSoundBuffer *buffer_of(IDirectMusicPort *port);
/* Opens DirectSound for a window when the program brings none. */
HRESULT open_output(IDirectSound *given, HWND window, IDirectSound **out);

HRESULT new_music(REFIID iid, void **out);
/* The DirectSound object that a program gave to IDirectMusic; NULL for none. */
IDirectSound *output_of(IDirectMusic *music);
HRESULT new_collection(REFIID iid, void **out);
/* The collection of the General MIDI sounds, which the synthesizer makes without waves. */
HRESULT default_collection(IDirectMusicCollection **out);
instrument *instrument_of(IDirectMusicInstrument *face);
HRESULT new_loader(REFIID iid, void **out);
HRESULT new_performance(REFIID iid, void **out);
HRESULT new_segment(REFIID iid, void **out);
HRESULT new_graph(REFIID iid, void **out);
HRESULT new_band(REFIID iid, void **out);
HRESULT new_wave(REFIID iid, void **out);
HRESULT new_style(REFIID iid, void **out);
HRESULT new_chord_map(REFIID iid, void **out);
HRESULT new_container(REFIID iid, void **out);
/* The object of any class of the library. */
HRESULT make(REFCLSID identity, REFIID iid, void **out);
