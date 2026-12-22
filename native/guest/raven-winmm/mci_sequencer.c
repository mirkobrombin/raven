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
