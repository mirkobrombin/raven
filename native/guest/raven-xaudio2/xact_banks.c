/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The wave banks of XACT (an .xwb file): in the program's memory, or in a file from which each wave is read as it plays. */
#include "xact_private.h"

#define COMPACT_OFFSET 0x1fffff
/* A file may only be read by whole sectors into memory that begins at one. */
#define SECTOR 2048u
#define MOST_WAVES 0xfffe

static xact_wave_bank *bank_of(xact_wave_bank_face *face) { return CONTAINING_RECORD(face, xact_wave_bank, face); }

xact_wave_bank *bank_named(xact_engine *engine, const char *name)
{
	for (xact_wave_bank *each = engine->wave_banks; each; each = each->next)
		if (!lstrcmpA(each->name, name))
			return each;
	return NULL;
}

/* ---- reading ---- */

/* Bytes of the bank, from its memory or from the sectors of its file that hold them. */
static HRESULT read_bank(const xact_wave_bank *self, UINT32 offset, void *out, UINT32 size)
{
	if (self->data) {
		if (offset > self->size || size > self->size - offset)
			return XACT_INVALID_DATA;
		memcpy(out, self->data + offset, size);
		return S_OK;
	}
	if (!size)
		return S_OK;
	const UINT64 at = (UINT64)self->file_offset + offset;
	const UINT32 lead = (UINT32)(at % SECTOR), whole = (lead + size + SECTOR - 1) / SECTOR * SECTOR;
	const UINT64 start = at - lead;
	OVERLAPPED state = {.Offset = (DWORD)start, .OffsetHigh = (DWORD)(start >> 32), .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
	BYTE *const sectors = VirtualAlloc(NULL, whole, MEM_COMMIT, PAGE_READWRITE);
	DWORD done = 0;
	HRESULT status = XACT_READ_FAILED;
	if (sectors && (self->engine->read_file(self->file, sectors, whole, &done, &state) || GetLastError() == ERROR_IO_PENDING) &&
		self->engine->read_result(self->file, &state, &done, TRUE) && done >= lead + size) {
		memcpy(out, sectors + lead, size);
		status = S_OK;
	}
	if (sectors)
		VirtualFree(sectors, 0, MEM_RELEASE);
	CloseHandle(state.hEvent);
	return status;
}

static HRESULT read_compact(xact_wave_bank *self, const xact_bank_data *about, const xact_region *entries, const xact_region *waves)
{
	for (UINT32 at = 0; at < self->count; ++at) {
		DWORD pair[2] = {0};
		const BOOL last = at + 1 == self->count;
		const HRESULT status = read_bank(self, entries->offset + at * 4, pair, last ? 4 : 8);
		if (FAILED(status))
			return status;
		xact_entry *const made = self->entries + at;
		const UINT32 start = (pair[0] & COMPACT_OFFSET) * about->alignment, end = last ? waves->length : (pair[1] & COMPACT_OFFSET) * about->alignment;
		if (end < start)
			return XACT_INVALID_DATA;
		made->format = about->format;
		made->play.offset = start;
		/* The eleven bits after the place tell by how much the wave falls short of the next. */
		made->play.length = end - start > pair[0] >> 21 ? end - start - (pair[0] >> 21) : 0;
		made->duration = wave_length(made) << 4;
	}
	return S_OK;
}

static HRESULT read_entries(xact_wave_bank *self, const xact_bank_data *about, const xact_region *entries, const xact_region *waves)
{
	const UINT32 size = about->entry_size < sizeof(xact_entry) ? about->entry_size : sizeof(xact_entry);
	HRESULT status = S_OK;
	if (self->flags & BANK_COMPACT)
		return read_compact(self, about, entries, waves);
	if (size < FIELD_OFFSET(xact_entry, play))
		return XACT_INVALID_DATA;
	for (UINT32 at = 0; at < self->count && SUCCEEDED(status); ++at) {
		status = read_bank(self, entries->offset + at * about->entry_size, self->entries + at, size);
		if (size < sizeof(xact_entry))
			self->entries[at].play.length = waves->length - self->entries[at].play.offset;
	}
	return status;
}

/* A table begins with the places of the tables of its waves, counted from its own end; ~0 is a wave without one. */
static HRESULT read_seek_tables(xact_wave_bank *self, const xact_region *from)
{
	HRESULT status = S_OK;
	if (!(self->seek_tables = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, self->count * sizeof *self->seek_tables)) ||
		!(self->seek_counts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, self->count * sizeof *self->seek_counts)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < self->count && SUCCEEDED(status); ++at) {
		UINT32 place, count = 0;
		status = read_bank(self, from->offset + at * 4, &place, 4);
		if (FAILED(status) || place == ~0u)
			continue;
		place += from->offset + self->count * 4;
		status = read_bank(self, place, &count, 4);
		if (FAILED(status) || !count)
			continue;
		if (count > from->length / 4)
			return XACT_INVALID_DATA;
		if (!(self->seek_tables[at] = HeapAlloc(GetProcessHeap(), 0, count * 4)))
			return E_OUTOFMEMORY;
		self->seek_counts[at] = count;
		status = read_bank(self, place + 4, self->seek_tables[at], count * 4);
	}
	return status;
}

static HRESULT open_bank(xact_wave_bank *self)
{
	xact_bank_header header = {0};
	xact_bank_data about;
	HRESULT status = read_bank(self, 0, &header, 8);
	if (FAILED(status))
		return status;
	if (header.magic != WAVE_BANK_MAGIC)
		return XACT_INVALID_DATA;
	/* The first of them had no version of the header: what is in its place is where the data after the header begins. */
	UINT32 next = 0;
	status = read_bank(self, 8, &next, sizeof next);
	if (FAILED(status))
		return status;
	status = read_bank(self, next == 8 + sizeof header.segments ? 8 : 12, header.segments, sizeof header.segments);
	if (SUCCEEDED(status))
		status = read_bank(self, header.segments[BANK_DATA].offset, &about, sizeof about);
	if (FAILED(status))
		return status;
	if (about.count > MOST_WAVES)
		return XACT_INVALID_DATA;
	self->flags = about.flags;
	self->count = about.count;
	memcpy(self->name, about.name, WAVE_NAME);
	if (self->data && self->flags & BANK_STREAMING)
		return XACT_INVALID_USAGE;
	if (!(self->entries = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (self->count + 1) * sizeof *self->entries)))
		return E_OUTOFMEMORY;
	const xact_region *const waves = header.segments + BANK_WAVES;
	status = read_entries(self, &about, header.segments + BANK_ENTRIES, waves);
	for (UINT32 at = 0; at < self->count && SUCCEEDED(status); ++at) {
		xact_region *const play = &self->entries[at].play;
		play->offset += waves->offset;
		if (self->data && (play->offset > self->size || play->length > self->size - play->offset))
			status = XACT_INVALID_DATA;
	}
	if (SUCCEEDED(status) && self->flags & BANK_HAS_SEEK_TABLES && header.segments[BANK_SEEK_TABLES].length)
		status = read_seek_tables(self, header.segments + BANK_SEEK_TABLES);
	if (SUCCEEDED(status) && self->flags & BANK_HAS_NAMES) {
		if (!(self->names = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, self->count * WAVE_NAME + 1)))
			return E_OUTOFMEMORY;
		status = read_bank(self, header.segments[BANK_NAMES].offset, self->names, self->count * WAVE_NAME);
	}
	return status;
}

/* ---- its calls ---- */

static HRESULT WINAPI bank_destroy(xact_wave_bank_face *face)
{
	xact_wave_bank *const self = bank_of(face);
	xact_engine *const engine = self->engine;
	EnterCriticalSection(&engine->lock);
	destroy_wave_bank(self);
	LeaveCriticalSection(&engine->lock);
	return S_OK;
}

static HRESULT WINAPI bank_count(xact_wave_bank_face *face, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = (WORD)bank_of(face)->count;
	return S_OK;
}

static WORD WINAPI bank_index(xact_wave_bank_face *face, const char *name)
{
	const xact_wave_bank *const self = bank_of(face);
	for (UINT32 at = 0; name && self->names && at < self->count; ++at)
		if (!strncmp(self->names + at * WAVE_NAME, name, WAVE_NAME))
			return (WORD)at;
	return XACT_NONE;
}

static HRESULT WINAPI bank_properties(xact_wave_bank_face *face, WORD index, xact_wave_properties *out)
{
	const xact_wave_bank *const self = bank_of(face);
	if (!out)
		return E_INVALIDARG;
	if (index >= self->count)
		return XACT_INVALID_WAVE;
	const xact_entry *const entry = self->entries + index;
	memset(out, 0, sizeof *out);
	if (self->names)
		memcpy(out->name, self->names + index * WAVE_NAME, WAVE_NAME);
	out->format = entry->format;
	out->duration = entry->duration >> 4;
	out->loop = entry->loop;
	out->streaming = (self->flags & BANK_STREAMING) != 0;
	return S_OK;
}

static HRESULT WINAPI bank_prepare(xact_wave_bank_face *face, WORD index, DWORD flags, DWORD offset, BYTE loops, xact_wave_face **out)
{
	xact_wave_bank *const self = bank_of(face);
	xact_wave *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	EnterCriticalSection(&self->engine->lock);
	const HRESULT status = wave_of_bank(self, index, flags, offset, loops, FALSE, FALSE, &made);
	if (SUCCEEDED(status)) {
		*out = &made->face;
		if (made->state & XACT_PREPARED)
			tell_wave(made, NOTICE_WAVE_PREPARED);
	}
	LeaveCriticalSection(&self->engine->lock);
	return status;
}

/* A program that does not ask for the wave leaves it to the engine. */
static HRESULT WINAPI bank_play(xact_wave_bank_face *face, WORD index, DWORD flags, DWORD offset, BYTE loops, xact_wave_face **out)
{
	xact_wave_bank *const self = bank_of(face);
	xact_wave *made;
	if (out)
		*out = NULL;
	EnterCriticalSection(&self->engine->lock);
	const HRESULT status = wave_of_bank(self, index, flags, offset, loops, FALSE, FALSE, &made);
	if (SUCCEEDED(status)) {
		made->unowned = !out;
		if (out)
			*out = &made->face;
		if (made->state & XACT_PREPARED)
			tell_wave(made, NOTICE_WAVE_PREPARED);
		play_wave(made);
	}
	LeaveCriticalSection(&self->engine->lock);
	return status;
}

static HRESULT WINAPI bank_stop(xact_wave_bank_face *face, WORD index, DWORD flags)
{
	xact_wave_bank *const self = bank_of(face);
	if (index >= self->count)
		return XACT_INVALID_WAVE;
	EnterCriticalSection(&self->engine->lock);
	for (xact_wave *each = self->engine->waves; each; each = each->next)
		if (each->bank == self && each->index == index && !each->cue)
			stop_wave(each, flags & XACT_STOP_IMMEDIATE);
	LeaveCriticalSection(&self->engine->lock);
	return S_OK;
}

static HRESULT WINAPI bank_state(xact_wave_bank_face *face, DWORD *out)
{
	xact_wave_bank *const self = bank_of(face);
	if (!out)
		return E_INVALIDARG;
	*out = XACT_PREPARED;
	EnterCriticalSection(&self->engine->lock);
	for (const xact_wave *each = self->engine->waves; each; each = each->next)
		if (each->bank == self)
			*out |= XACT_IN_USE;
	LeaveCriticalSection(&self->engine->lock);
	return S_OK;
}

static const struct xact_wave_bank_face_calls bank_calls = {bank_destroy, bank_count, bank_index, bank_properties, bank_prepare, bank_play, bank_stop, bank_state};
static const void *const first_bank_calls[] = {bank_destroy, bank_state};
const void *calls_of_wave_bank(BOOL first) { return first ? (const void *)first_bank_calls : &bank_calls; }

/* ---- making and ending them ---- */

static void free_bank(xact_wave_bank *gone)
{
	for (UINT32 at = 0; gone->seek_tables && at < gone->count; ++at)
		HeapFree(GetProcessHeap(), 0, gone->seek_tables[at]);
	HeapFree(GetProcessHeap(), 0, gone->seek_tables);
	HeapFree(GetProcessHeap(), 0, gone->seek_counts);
	HeapFree(GetProcessHeap(), 0, gone->entries);
	HeapFree(GetProcessHeap(), 0, gone->names);
	CoTaskMemFree(gone->managed);
	HeapFree(GetProcessHeap(), 0, gone);
}

static HRESULT add_bank(xact_engine *engine, xact_wave_bank *made, xact_wave_bank_face **out)
{
	made->engine = engine;
	made->face.calls = calls_of_wave_bank(engine->is_first);
	const HRESULT status = open_bank(made);
	if (FAILED(status)) {
		made->managed = NULL;
		free_bank(made);
		return status;
	}
	made->next = engine->wave_banks;
	engine->wave_banks = made;
	*out = &made->face;
	tell(engine, &(xact_notice){.type = NOTICE_WAVE_BANK_PREPARED, .wave_bank = &made->face});
	return S_OK;
}

HRESULT make_memory_bank(xact_engine *engine, const void *data, UINT32 size, UINT32 flags, xact_wave_bank_face **out)
{
	xact_wave_bank *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->data = data;
	made->size = size;
	made->managed = flags & XACT_MANAGE_DATA ? (void *)data : NULL;
	return add_bank(engine, made, out);
}

HRESULT make_streaming_bank(xact_engine *engine, const xact_streaming *from, xact_wave_bank_face **out)
{
	xact_wave_bank *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->file = from->file;
	made->file_offset = from->offset;
	return add_bank(engine, made, out);
}

void destroy_wave_bank(xact_wave_bank *gone)
{
	xact_engine *const engine = gone->engine;
	xact_wave_bank **at = &engine->wave_banks;
	/* The cues that play from it go with it, and with them all their waves. */
	for (xact_wave *each = engine->waves; each;) {
		if (each->bank != gone) {
			each = each->next;
			continue;
		}
		if (each->cue)
			destroy_cue(each->cue);
		else
			destroy_wave(each);
		each = engine->waves;
	}
	tell(engine, &(xact_notice){.type = NOTICE_WAVE_BANK_DESTROYED, .wave_bank = &gone->face});
	while (*at && *at != gone)
		at = &(*at)->next;
	if (*at)
		*at = gone->next;
	free_bank(gone);
}

HRESULT wave_of_bank(xact_wave_bank *bank, UINT32 index, UINT32 flags, UINT32 offset, BYTE loops, BOOL filtered, BOOL reverberant, xact_wave **out)
{
	if (index >= bank->count)
		return XACT_INVALID_WAVE;
	const xact_entry *const entry = bank->entries + index;
	wave_source source = {.entry = *entry, .data = bank->data ? bank->data + entry->play.offset : NULL, .file = bank->file, .file_offset = bank->file_offset + entry->play.offset};
	if (bank->seek_tables) {
		source.seek_table = bank->seek_tables[index];
		source.seek_count = bank->seek_counts[index];
	}
	return make_wave(bank->engine, &source, bank, index, flags, offset, loops, filtered, reverberant, out);
}
