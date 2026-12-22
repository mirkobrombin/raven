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

static MCIERROR read_song(mci_device *device, song *song, const BYTE *data, DWORD size)
{
	/* An RMI file holds the MIDI file in a chunk of a RIFF. */
	if (size > 20 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "RMIDdata", 8)) {
		data += 20;
		size -= 20;
	}
	if (size < 14 || memcmp(data, "MThd", 4) || big(data + 4, 4) < 6 || big(data + 4, 4) > size - 8)
		return MCIERR_INVALID_FILE;
	const DWORD format = big(data + 8, 2), count = big(data + 10, 2);
	song->division = big(data + 12, 2);
	/* A film division counts at least one tick a frame, and the songs of format 2 are each on their own. */
	if (!song->division || (song->division & 0x80ff) == 0x8000 || !count || format > 1)
		return MCIERR_INVALID_FILE;
	track *tracks = ALLOC(count * sizeof *tracks);
	if (!tracks)
		return MCIERR_OUT_OF_MEMORY;
	const BYTE *body = data + 8 + big(data + 4, 4), *end = data + size;
	DWORD found = find_tracks(body, end, tracks, count), length = 0;
	MCIERROR result = found ? 0 : MCIERR_INVALID_FILE;
	if (!result) {
		song->count = merge(tracks, found, NULL, &length) + 1;
		song->events = ALLOC(song->count * sizeof *song->events);
		result = song->events ? 0 : MCIERR_OUT_OF_MEMORY;
	}
	if (!result) {
		found = find_tracks(body, end, tracks, count);
		/* A song has the tempo of 120 quarter notes a minute until it says another. */
		song->events[0].event = MEVT_TEMPO << 24 | 500000;
		merge(tracks, found, song->events + 1, &length);
		device->length = length;
	}
	FREE(tracks);
	return result;
}

static MCIERROR song_open(mci_device *device)
{
	song *song = device->media = ALLOC(sizeof *song);
	if (!song)
		return MCIERR_OUT_OF_MEMORY;
	song->division = 24;
	if (!device->path)
		return 0;
	DWORD size;
	if (!(song->file = mci_read(device->path, &size)))
		return GetFileAttributesW(device->path) == INVALID_FILE_ATTRIBUTES ? MCIERR_FILE_NOT_FOUND : MCIERR_FILE_READ;
	const MCIERROR result = read_song(device, song, song->file, size);
	if (!result && song->division & 0x8000)
		device->format = MCI_FORMAT_MILLISECONDS;
	return result;
}

static void song_close(mci_device *device)
{
	song *song = device->media;
	if (song->events)
		FREE(song->events);
	if (song->file)
		FREE(song->file);
	FREE(song);
}

/* ----- Time ----- */

/* The microseconds of a number of ticks at a tempo. */
static UINT64 ticks_time(const song *song, DWORD ticks, DWORD tempo)
{
	if (song->division & 0x8000)
		return (UINT64)ticks * 1000000 / ((256 - (song->division >> 8 & 0xff)) * (song->division & 0xff));
	return (UINT64)ticks * tempo / song->division;
}

/* The time of a tick, or with a time to reach, the tick it falls in. */
static UINT64 walk(const song *song, DWORD tick, UINT64 reach, DWORD *reached)
{
	UINT64 time = 0;
	DWORD at = 0, tempo = 500000;
	for (DWORD index = 0; index <= song->count; ++index) {
		const song_event *event = &song->events[index];
		const BOOL last = index == song->count;
		if (!last && MEVT_EVENTTYPE(event->event) != MEVT_TEMPO)
			continue;
		const DWORD until = last || event->tick > tick ? tick : event->tick;
		const UINT64 span = ticks_time(song, until - at, tempo);
		if (reached && time + span >= reach) {
			const UINT64 whole = until - at;
			*reached = at + (span ? (DWORD)((reach - time) * whole / span) : 0);
			return reach;
		}
		time += span;
		at = until;
		if (last || event->tick >= tick)
			break;
		if (MEVT_EVENTPARM(event->event))
			tempo = MEVT_EVENTPARM(event->event);
	}
	if (reached)
		*reached = at;
	return time;
}

static DWORD film_rate(DWORD format)
{
	return format == MCI_FORMAT_SMPTE_24 ? 24 : format == MCI_FORMAT_SMPTE_25 ? 25 : format == MCI_FORMAT_SMPTE_30 || format == MCI_FORMAT_SMPTE_30DROP ? 30 : 0;
}

static BOOL song_to_units(mci_device *device, DWORD format, DWORD value, DWORD *units)
{
	const song *song = device->media;
	const DWORD rate = film_rate(format);
	UINT64 time = (UINT64)value * 1000;
	if (format == MCI_SEQ_FORMAT_SONGPTR && !(song->division & 0x8000)) {
		*units = (DWORD)((UINT64)value * song->division / 4);
		/* The last whole sixteenth stands for the very end. */
		if (value && value == (DWORD)((UINT64)device->length * 4 / song->division))
			*units = device->length;
		return TRUE;
	}
	if (rate)
		time = ((value & 0xff) * 3600 + (value >> 8 & 0xff) * 60 + (value >> 16 & 0xff)) * 1000000ull + (UINT64)(value >> 24) * 1000000 / rate;
	else if (format != MCI_FORMAT_MILLISECONDS)
		return FALSE;
	*units = 0;
	if (!song->events || !time)
		return TRUE;
	const UINT64 whole = walk(song, device->length, 0, NULL);
	if (time / 1000 == whole / 1000)
		*units = device->length;
	else if (time > whole)
		*units = 0xffffffff;
	else
		walk(song, device->length, time, units);
	return TRUE;
}

static BOOL song_from_units(mci_device *device, DWORD format, DWORD units, DWORD *value)
{
	const song *song = device->media;
	const DWORD rate = film_rate(format);
	if (format == MCI_SEQ_FORMAT_SONGPTR) {
		*value = (DWORD)((UINT64)units * 4 / song->division);
		return TRUE;
	}
	const UINT64 time = song->events ? walk(song, units, 0, NULL) : 0;
	const DWORD seconds = (DWORD)(time / 1000000);
	*value = !rate ? (DWORD)(time / 1000) : seconds / 3600 | seconds / 60 % 60 << 8 | seconds % 60 << 16 | (DWORD)(time % 1000000 * rate / 1000000) << 24;
	return TRUE;
}

/* ----- Playing ----- */

/* An event of the stream: three numbers, then the bytes of a long one filled up to a whole number. */
static BYTE *put_event(BYTE *at, DWORD delta, const song_event *event)
{
	MIDIEVENT *out = (MIDIEVENT *)at;
	const BOOL headed = event->data && event->event & MEVT_F_CALLBACK;
	const DWORD size = event->data ? MEVT_EVENTPARM(event->event) + headed : 0;
	out->dwDeltaTime = delta;
	out->dwStreamID = 0;
	out->dwEvent = event->data ? MEVT_F_LONG | size : event->event;
	if (size) {
		BYTE *bytes = (BYTE *)out->dwParms;
		if (headed)
			*bytes++ = 0xf0;
		memcpy(bytes, event->data, size - headed);
	}
	return at + offsetof(MIDIEVENT, dwParms) + ((size + 3) & ~3u);
}

static BOOL note(const song_event *event) { return !event->data && !(event->event >> 24) && ((event->event & 0xe0) == 0x80); }

static MCIERROR song_start(mci_device *device, DWORD from, DWORD to)
{
	song *song = device->media;
	SIZE_T room = 2 * sizeof(MIDIEVENT);
	for (DWORD index = 0; index < song->count; ++index)
		room += sizeof(MIDIEVENT) + (song->events[index].data ? MEVT_EVENTPARM(song->events[index].event) + 1 : 0);
	BYTE *data = ALLOC(room), *at = data;
	if (!data)
		return MCIERR_OUT_OF_MEMORY;
	DWORD last = from;
	for (DWORD index = 0; index < song->count && song->events[index].tick <= to; ++index) {
		const song_event *event = &song->events[index];
		/* What comes before the start still chooses the instruments, the volumes and the tempo. */
		if (event->tick < from && note(event))
			continue;
		const DWORD tick = event->tick < from ? from : event->tick;
		at = put_event(at, tick - last, event);
		last = tick;
	}
	const song_event end = {to, MEVT_NOP << 24, NULL};
	at = put_event(at, to - last, &end);

	MIDIPROPTIMEDIV division = {sizeof division, song->division};
	UINT port = MIDI_MAPPER;
	const MMRESULT opened = midiStreamOpen(&song->stream, &port, 1, (DWORD_PTR)device->progress, 0, CALLBACK_EVENT);
	if (opened) {
		song->stream = NULL;
		FREE(data);
		return opened == MIDIERR_NODEVICE ? MCIERR_SEQ_PORT_MAPNODEVICE : MCIERR_SEQ_PORT_MISCERROR;
	}
	midiStreamProperty(song->stream, (BYTE *)&division, MIDIPROP_SET | MIDIPROP_TIMEDIV);
	song->from = from;
	memset(&song->header, 0, sizeof song->header);
	song->header.lpData = (char *)data;
	song->header.dwBufferLength = song->header.dwBytesRecorded = (DWORD)(at - data);
	midiOutPrepareHeader((HMIDIOUT)song->stream, &song->header, sizeof song->header);
	midiStreamOut(song->stream, &song->header, sizeof song->header);
	midiStreamRestart(song->stream);
	return 0;
}

static void song_stop(mci_device *device)
{
	song *song = device->media;
	if (!song->stream)
		return;
	midiStreamStop(song->stream);
	midiOutUnprepareHeader((HMIDIOUT)song->stream, &song->header, sizeof song->header);
	midiStreamClose(song->stream);
	FREE(song->header.lpData);
	song->stream = NULL;
}

static void song_pause(mci_device *device, BOOL paused)
{
	const song *song = device->media;
	if (paused)
		midiStreamPause(song->stream);
	else
		midiStreamRestart(song->stream);
}

static DWORD song_position(mci_device *device)
{
	const song *song = device->media;
	MMTIME time = {TIME_TICKS};
	return song->stream && !midiStreamPosition(song->stream, &time, sizeof time) ? song->from + time.u.ticks : song->from;
}

static BOOL song_finished(mci_device *device) { return (((song *)device->media)->header.dwFlags & MHDR_DONE) != 0; }

/* ----- Settings ----- */

/* The tempo a song starts with, in quarter notes a minute; of one counted in film frames, in frames a second. */
static DWORD song_tempo(const song *song)
{
	if (song->division & 0x8000)
		return 256 - (song->division >> 8 & 0xff);
	DWORD tempo = 500000;
	for (DWORD index = 0; index < song->count && !song->events[index].tick; ++index) {
		const DWORD event = song->events[index].event;
		if (MEVT_EVENTTYPE(event) == MEVT_TEMPO && MEVT_EVENTPARM(event))
			tempo = MEVT_EVENTPARM(event);
	}
	return (60000000 + tempo / 2) / tempo;
}

static MCIERROR song_status(mci_device *device, DWORD item, DWORD_PTR *value)
{
	const song *song = device->media;
	switch (item) {
	case MCI_SEQ_STATUS_TEMPO:
		*value = song_tempo(song);
		return 0;
	case MCI_SEQ_STATUS_PORT:
		*value = MCI_SEQ_MAPPER;
		return 0;
	case MCI_SEQ_STATUS_SLAVE:
		*value = MCI_SEQ_FILE;
		return 0;
	case MCI_SEQ_STATUS_MASTER:
		*value = MCI_SEQ_NONE;
		return 0;
	case MCI_SEQ_STATUS_OFFSET:
		*value = 0;
		return 0;
	case MCI_SEQ_STATUS_DIVTYPE:
		*value = !(song->division & 0x8000) ? MCI_SEQ_DIV_PPQN : song_tempo(song) == 24 ? MCI_SEQ_DIV_SMPTE_24 :
			song_tempo(song) == 25 ? MCI_SEQ_DIV_SMPTE_25 : song_tempo(song) == 29 ? MCI_SEQ_DIV_SMPTE_30DROP : MCI_SEQ_DIV_SMPTE_30;
		return 0;
	default:
		return MCIERR_UNSUPPORTED_FUNCTION;
	}
}

static MCIERROR song_set(mci_device *device, DWORD_PTR flags, const void *params)
{
	const MCI_SEQ_SET_PARMS *set = params;
	const song *song = device->media;
	if (flags & MCI_SEQ_SET_PORT && set->dwPort && set->dwPort != MCI_SEQ_MAPPER && set->dwPort != MIDI_MAPPER)
		return MCIERR_SEQ_PORT_NONEXISTENT;
	if (!(flags & MCI_SEQ_SET_TEMPO))
		return 0;
	if (!set->dwTempo || song->division & 0x8000)
		return MCIERR_OUTOFRANGE;
	/* Every tempo of the song changes by the same share, so its own changes stay. */
	const DWORD own = song_tempo(song);
	for (DWORD index = 0; index < song->count; ++index) {
		song_event *event = &song->events[index];
		if (MEVT_EVENTTYPE(event->event) != MEVT_TEMPO)
			continue;
		const UINT64 tempo = (UINT64)MEVT_EVENTPARM(event->event) * own / set->dwTempo;
		event->event = MEVT_TEMPO << 24 | (DWORD)(tempo < 1 ? 1 : tempo > 0xffffff ? 0xffffff : tempo);
	}
	return 0;
}

const mci_driver mci_sequencer = {L"sequencer", L"MIDI Sequencer", MCI_DEVTYPE_SEQUENCER, MCI_SEQ_FORMAT_SONGPTR, song_open, song_close,
	song_start, song_stop, song_pause, song_position, song_finished, song_to_units, song_from_units, song_status, song_set, NULL, NULL};
