/* SPDX-License-Identifier: MIT
 *
 * The sequencer type of the MCI: a standard MIDI file, its tracks merged into one list of events, played as a stream of the MIDI output.
 * Its units are the ticks of the file.
 */
#include "mci.h"

typedef struct song_event {
	DWORD tick;
	/* As a stream has it: a short message, a tempo, or the size of the exclusive message in data. */
	DWORD event;
	const BYTE *data;
} song_event;

typedef struct song {
	BYTE *file;
	song_event *events;
	DWORD count, division;
	HMIDISTRM stream;
	MIDIHDR header;
	DWORD from;
} song;

typedef struct track {
	const BYTE *at, *end;
	DWORD tick;
	BYTE status;
	BOOL done;
} track;

static DWORD big(const BYTE *data, int size)
{
	DWORD value = 0;
	while (size--)
		value = value << 8 | *data++;
	return value;
}

/* A number of seven bits a byte; an end in the middle ends the track. */
static DWORD variable(track *track)
{
	DWORD value = 0;
	for (int count = 0; count < 4; ++count) {
		if (track->at >= track->end) {
			track->done = TRUE;
			return 0;
		}
		const BYTE byte = *track->at++;
		value = value << 7 | (byte & 0x7f);
		if (!(byte & 0x80))
			break;
	}
	return value;
}

static void next_delta(track *track)
{
	if (track->at >= track->end)
		track->done = TRUE;
	else
		track->tick += variable(track);
}

/* Reads the event a track stands at, whose delta was read before; FALSE when it is nothing to play. */
static BOOL read_event(track *track, song_event *event)
{
	BYTE status = track->at < track->end ? *track->at : 0;
	event->tick = track->tick;
	event->data = NULL;
	if (status & 0x80)
		++track->at;
	else
		status = track->status;
	if (status < 0x80) {
		track->done = TRUE;
		return FALSE;
	}
	if (status < 0xf0) {
		const DWORD count = (status & 0xe0) == 0xc0 ? 1 : 2;
		track->status = status;
		if ((DWORD)(track->end - track->at) < count) {
			track->done = TRUE;
			return FALSE;
		}
		event->event = status | track->at[0] << 8 | (count == 2 ? track->at[1] << 16 : 0);
		track->at += count;
		return TRUE;
	}
	const BYTE kind = status == 0xff && track->at < track->end ? *track->at++ : 0;
	const DWORD size = variable(track);
	if (track->done || size > (DWORD)(track->end - track->at)) {
		track->done = TRUE;
		return FALSE;
	}
	const BYTE *data = track->at;
	track->at += size;
	if (status == 0xff) {
		if (kind == 0x2f)
			track->done = TRUE;
		event->event = size == 3 ? MEVT_TEMPO << 24 | big(data, 3) : 0;
		return kind == 0x51 && size == 3;
	}
	/* The file leaves the F0 of an exclusive message out of its size, and of its bytes. */
	event->data = data;
	event->event = MEVT_F_LONG | size | (status == 0xf0 ? MEVT_F_CALLBACK : 0);
	return size && size < 0x10000;
}

/* ----- Reading the file ----- */

/* Merges the tracks in the order of their ticks, the earlier track first at the same one; only counts them without events. */
static DWORD merge(track *tracks, DWORD count, song_event *events, DWORD *length)
{
	DWORD made = 0;
	for (;;) {
		track *next = NULL;
		for (DWORD index = 0; index < count; ++index)
			if (!tracks[index].done && (!next || tracks[index].tick < next->tick))
				next = &tracks[index];
		if (!next)
			return made;
		song_event event;
		*length = next->tick;
		if (read_event(next, &event)) {
			if (events)
				events[made] = event;
			++made;
		}
		if (!next->done)
			next_delta(next);
	}
}

/* The tracks of the file from where they start; how many there are. */
static DWORD find_tracks(const BYTE *at, const BYTE *end, track *tracks, DWORD most)
{
	DWORD found = 0;
	while (end - at >= 8) {
		const DWORD size = big(at + 4, 4), left = (DWORD)(end - at - 8);
		if (!memcmp(at, "MTrk", 4) && found < most) {
			track *track = &tracks[found++];
			memset(track, 0, sizeof *track);
			track->at = at + 8;
			track->end = at + 8 + (size < left ? size : left);
			next_delta(track);
		}
		if (size > left)
			break;
		at += 8 + size;
	}
	return found;
}
