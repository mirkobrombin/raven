/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: segments made of MIDI files. */
#include "track.h"

typedef struct {
	const BYTE *at, *end;
} reader;

typedef struct {
	segment *segment;
	IDirectMusicTrack *notes, *tempos, *signatures, *bands;
	DWORD division;
	MUSIC_TIME last;
	/* What each channel plays, once a program change has said so. */
	DWORD patches[16], programs;
	/* The notes that wait for their end: when they began, with 1 added, and how loud. */
	struct { MUSIC_TIME from; BYTE velocity; } open[16][128];
} midi;

static BYTE take(reader *from) { return from->at < from->end ? *from->at++ : 0; }

static DWORD take_number(reader *from)
{
	DWORD value = 0, count = 0;
	BYTE byte;
	do {
		byte = take(from);
		value = value << 7 | (byte & 0x7f);
	} while (byte & 0x80 && ++count < 4);
	return value;
}

static DWORD big(const BYTE *from, DWORD size)
{
	DWORD value = 0;
	while (size--)
		value = value << 8 | *from++;
	return value;
}

static MUSIC_TIME to_ticks(const midi *self, ULONGLONG time) { return (MUSIC_TIME)min(time * DMUS_PPQ / self->division, 0x3fffffffULL); }

static void put_note(midi *self, MUSIC_TIME from, MUSIC_TIME duration, BYTE channel, BYTE status, BYTE first, BYTE second)
{
	const sequence_item item = {.time = from, .duration = duration, .channel = channel, .status = status, .first = first, .second = second};
	add_item(self->notes, &item);
}

static void end_note(midi *self, MUSIC_TIME time, BYTE channel, BYTE note)
{
	if (!self->open[channel][note].from)
		return;
	put_note(self, self->open[channel][note].from - 1, max(time - (self->open[channel][note].from - 1), 1), channel, 0x90, note,
		self->open[channel][note].velocity);
	self->open[channel][note].from = 0;
}

/* The band of a program change has the instruments of all channels so far, as a start in the middle of the file needs them. */
static void change_program(midi *self, MUSIC_TIME time, BYTE channel)
{
	band_item item = {time, 0, make_band()};
	DWORD index;
	self->programs |= 1u << channel;
	if (!item.band)
		return;
	for (index = 0; index < 16; ++index) {
		DMUS_IO_INSTRUMENT about = {.dwPatch = self->patches[index], .dwPChannel = index, .dwFlags = DMUS_IO_INST_PATCH | DMUS_IO_INST_BANKSELECT};
		if (index == 9)
			about.dwPatch |= 0x80000000;
		if (self->programs >> index & 1)
			add_player(item.band, &about, NULL);
	}
	if (FAILED(add_item(self->bands, &item)))
		thing_release(&item.band->thing);
}
