/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * MPEG layer 3, which is only read. A frame is made into sounds once something of the next one is there, or the program says that nothing follows. */
#include "layer3.h"
#include "codec.h"

#define HEAD 4

typedef struct {
	layer3 reader;
	/* What was given and not read yet. */
	BYTE *held;
	DWORD held_size, held_room;
	SHORT sounds[LAYER3_MOST];
} mpeg_state;

static BOOL mpeg_right(const WAVEFORMATEX *format)
{
	return format->cbSize >= MPEGLAYER3_WFX_EXTRA_BYTES && !format->wBitsPerSample && ((const MPEGLAYER3WAVEFORMAT *)format)->wID != MPEGLAYER3_ID_UNKNOWN;
}
static DWORD mpeg_frames(const WAVEFORMATEX *format) { return format->nSamplesPerSec < 32000 ? 576 : 1152; }
static DWORD mpeg_size(const WAVEFORMATEX *format) { return max(mpeg_frames(format) * format->nAvgBytesPerSec / format->nSamplesPerSec, 1); }

static BOOL mpeg_unpacks_to(const WAVEFORMATEX *packed, const WAVEFORMATEX *plain)
{
	const DWORD rate = packed->nSamplesPerSec, wanted = plain->nSamplesPerSec;
	return plain->nChannels <= packed->nChannels && (wanted == rate || wanted == rate / 2 || wanted == rate / 4);
}

static void mpeg_reset(conversion *self)
{
	mpeg_state *const state = self->state;
	layer3_prepare();
	memset(&state->reader, 0, sizeof state->reader);
	state->held_size = 0;
}
static void mpeg_close(conversion *self)
{
	mpeg_state *const state = self->state;
	if (state->held)
		HeapFree(GetProcessHeap(), 0, state->held);
}

static BOOL hold(mpeg_state *state, const BYTE *from, DWORD count)
{
	if (count > state->held_room - state->held_size) {
		const DWORD room = state->held_size + count;
		BYTE *const more = room < count ? NULL : state->held ? HeapReAlloc(GetProcessHeap(), 0, state->held, room) : HeapAlloc(GetProcessHeap(), 0, room);
		if (!more)
			return FALSE;
		state->held = more;
		state->held_room = room;
	}
	memcpy(state->held + state->held_size, from, count);
	state->held_size += count;
	return TRUE;
}

/* The next whole frame behind `at`, past what is none; its place, or -1 while more has to come. */
static int next_frame(const mpeg_state *state, DWORD at, BOOL last, layer3_frame *out)
{
	while (at + HEAD <= state->held_size && !layer3_read(state->held + at, out))
		++at;
	return at + HEAD <= state->held_size && at + out->size + !last <= state->held_size ? (int)at : -1;
}
