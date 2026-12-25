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
