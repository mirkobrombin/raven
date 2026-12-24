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

static void read_event(midi *self, MUSIC_TIME time, BYTE status, reader *from)
{
	const BYTE channel = status & 15, first = take(from) & 0x7f;
	const BYTE second = (status & 0xe0) == 0xc0 ? 0 : take(from) & 0x7f;
	switch (status & 0xf0) {
	case 0x90:
		end_note(self, time, channel, first);
		if (second) {
			self->open[channel][first].from = time + 1;
			self->open[channel][first].velocity = second;
		}
		break;
	case 0x80: end_note(self, time, channel, first); break;
	case 0xc0:
		self->patches[channel] = (self->patches[channel] & 0xffff00) | first;
		change_program(self, time, channel);
		break;
	case 0xb0:
		if (first == 0)
			self->patches[channel] = (self->patches[channel] & 0x00ffff) | (DWORD)second << 16;
		else if (first == 32)
			self->patches[channel] = (self->patches[channel] & 0xff00ff) | (DWORD)second << 8;
		else
			put_note(self, time, 0, channel, status & 0xf0, first, second);
		break;
	default: put_note(self, time, 0, channel, status & 0xf0, first, second); break;
	}
}

static void read_meta(midi *self, MUSIC_TIME time, BYTE type, const BYTE *data, DWORD size)
{
	if (type == 0x51 && size >= 3 && big(data, 3)) {
		const DMUS_IO_TEMPO_ITEM item = {.lTime = time, .dblTempo = 60000000.0 / big(data, 3)};
		add_item(self->tempos, &item);
	} else if (type == 0x58 && size >= 4) {
		const DMUS_IO_TIMESIGNATURE_ITEM item = {time, max(data[0], 1), (BYTE)(1u << min(data[1], 7)), 4};
		add_item(self->signatures, &item);
	}
}

static void read_row(midi *self, reader from)
{
	ULONGLONG time = 0;
	BYTE status = 0;
	BYTE channel, note;
	while (from.at < from.end) {
		time += take_number(&from);
		if (*from.at & 0x80)
			status = take(&from);
		if (status == 0xff || status == 0xf0 || status == 0xf7) {
			const BYTE type = status == 0xff ? take(&from) : 0;
			const DWORD said = take_number(&from), size = min(said, (DWORD)(from.end - from.at));
			if (status == 0xff && type == 0x2f)
				break;
			if (status == 0xff)
				read_meta(self, to_ticks(self, time), type, from.at, size);
			from.at += size;
			status = 0;
		} else if (status >= 0x80 && status < 0xf0) {
			read_event(self, to_ticks(self, time), status, &from);
		} else {
			break;
		}
	}
	self->last = max(self->last, to_ticks(self, time));
	for (channel = 0; channel < 16; ++channel)
		for (note = 0; note < 128; ++note)
			end_note(self, to_ticks(self, time), channel, note);
}

static IDirectMusicTrack *new_row(midi *self, REFCLSID identity)
{
	IDirectMusicTrack *const track = make_track(identity);
	/* The segment has the reference that the caller works with. */
	if (track) {
		if (FAILED(add_track(self->segment, track, 1, DMUS_TRACKCONFIG_DEFAULT))) {
			IDirectMusicTrack_Release(track);
			return NULL;
		}
		IDirectMusicTrack_Release(track);
	}
	return track;
}

HRESULT load_midi(segment *segment, const BYTE *data, DWORD size)
{
	midi *self;
	DWORD at, division;
	if (size < 14 || big(data + 4, 4) < 6)
		return DMUS_E_INVALIDFILE;
	division = big(data + 12, 2);
	/* Frames of a film a second and parts of each: as many ticks as fall on a beat at 120 beats a minute. */
	if (division & 0x8000)
		division = (0x100 - (division >> 8)) * max(division & 0xff, 1) / 2;
	if (!(self = LocalAlloc(LPTR, sizeof *self)))
		return E_OUTOFMEMORY;
	self->segment = segment;
	self->division = max(division, 1);
	if (!(self->tempos = new_row(self, &CLSID_DirectMusicTempoTrack)) || !(self->signatures = new_row(self, &CLSID_DirectMusicTimeSigTrack)) ||
		!(self->bands = new_row(self, &CLSID_DirectMusicBandTrack)) || !(self->notes = new_row(self, &CLSID_DirectMusicSeqTrack))) {
		LocalFree(self);
		return E_OUTOFMEMORY;
	}
	for (at = 8 + big(data + 4, 4); at < size && size - at >= 8;) {
		const DWORD length = min(big(data + at + 4, 4), size - at - 8);
		if (!memcmp(data + at, "MTrk", 4)) {
			const reader row = {data + at + 8, data + at + 8 + length};
			read_row(self, row);
		}
		at += 8 + length;
	}
	segment->length = max(self->last, 1);
	segment->repeats = 0;
	LocalFree(self);
	return S_OK;
}
