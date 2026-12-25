/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filter that makes an AVI file of streams. The chunks go out as the samples come in, whatever interleaving
 * is asked for; the header goes out once empty and again with its counts when all has ended or the graph stops.
 *
 * The file is one RIFF of up to 4 GB with the index at its end, as AVI was before its extension. */
#include "qcap.h"
#include <stddef.h>
#include <vfw.h>

enum { HEADER_BYTES = 2048, PART_BYTES = 65536, MOST_INPUTS = 32, KEY_FRAME = 0x10, HAS_INDEX = 0x10, INTERLEAVED = 0x100 };
#define LARGEST_FILE 0xfff00000ull

typedef struct {
	pin pin;
	/* The number of the stream in the file while the graph is not stopped. */
	int number;
	DWORD chunks, largest, start;
	ULONGLONG bytes;
} input;

typedef struct {
	DWORD id, flags, offset, size;
} index_entry;

typedef struct {
	filter filter;
	IConfigAviMux config;
	IConfigInterleaving interleaving;
	IUnknown *seeking;
	LONG master;
	BOOL old_index;
	InterleavingMode mode;
	REFERENCE_TIME every, before;
	/* Held while a chunk is written. */
	CRITICAL_SECTION lock;
	ULONGLONG position;
	index_entry *index;
	DWORD used, room;
	BOOL begun, done;
} mixer;

static ULONG reference_mixer(mixer *self) { return reference_filter(&self->filter); }
static ULONG release_mixer(mixer *self) { return release_filter(&self->filter); }
static HRESULT query_mixer(mixer *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }
FACE_OF(mixer, IConfigAviMux, config, query_mixer, reference_mixer, release_mixer)
FACE_OF(mixer, IConfigInterleaving, interleaving, query_mixer, reference_mixer, release_mixer)

static input *input_at(const mixer *self, ULONG index) { return (input *)self->filter.pins[index + 1]; }
static ULONG inputs(const mixer *self) { return self->filter.count - 1; }

/* ---- what the program sets ---- */

static HRESULT WINAPI config_set_master(IConfigAviMux *self, LONG stream)
{
	mixer *const mine = of_config(self);
	if (stream < -1)
		return E_INVALIDARG;
	mine->master = stream;
	return S_OK;
}
static HRESULT WINAPI config_master(IConfigAviMux *self, LONG *out) { return out ? (*out = of_config(self)->master, S_OK) : E_POINTER; }
static HRESULT WINAPI config_set_index(IConfigAviMux *self, BOOL old) { return of_config(self)->old_index = old, S_OK; }
static HRESULT WINAPI config_index(IConfigAviMux *self, BOOL *out) { return out ? (*out = of_config(self)->old_index, S_OK) : E_POINTER; }
static IConfigAviMuxVtbl config_table = {config_query, config_reference, config_release, config_set_master, config_master, config_set_index, config_index};
