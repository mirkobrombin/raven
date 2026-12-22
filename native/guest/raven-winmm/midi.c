/* SPDX-License-Identifier: MIT
 *
 * The MIDI output: one device, the software synthesizer, each handle with a synthesizer and a stream of the sound engine of its own. A
 * thread renders a little ahead of what is heard and, for a handle opened as a stream, takes the events out of the program's buffers as
 * their time comes, to the frame. It calls the program back without holding the device's lock, so a callback may queue the next buffer.
 */
#include "winmm_private.h"
#include "synth.h"

#define MIDI_RATE 44100
#define REPORTS 64

/* What the thread has to tell the program once it lets go of the lock. */
typedef struct report {
	UINT message;
	MIDIHDR *header;
	DWORD offset;
} report;

typedef struct midi_out {
	struct midi_out *next;
	CRITICAL_SECTION lock;
	notify notify;
	HANDLE stream, period, wake, thread;
	DWORD thread_id;
	RavenAudioShared *shared;
	short *ring;
	synth *synth;
	DWORD volume;
	BOOL started, closing, closed_by_worker;
	/* The rest is a stream's: whether it was opened as one and runs, its queue with the place in the first buffer, and its clock. */
	BOOL sequenced, running;
	MIDIHDR *first, *last;
	DWORD offset;
	DWORD division, tempo;
	/* The frames left until the next event, once its delta was read, and the ticks and frames since the stream started. */
	BOOL timed;
	double until, ticks;
	UINT64 frames;
	report reports[REPORTS];
	UINT report_count;
} midi_out;

static CRITICAL_SECTION midi_lock;
static midi_out *outputs;
static DWORD synth_volume = 0xffffffff;

void midi_init(void)
{
	InitializeCriticalSection(&midi_lock);
	synth_init();
}

/* The open device of a handle, with its lock held, as wave_of has it. */
static midi_out *midi_of(void *handle)
{
	midi_out *found = NULL;
	EnterCriticalSection(&midi_lock);
	for (midi_out *each = outputs; each && !found; each = each->next)
		if ((void *)each == handle)
			found = each;
	if (found) {
		EnterCriticalSection(&found->lock);
		if (found->closing) {
			LeaveCriticalSection(&found->lock);
			found = NULL;
		}
	}
	LeaveCriticalSection(&midi_lock);
	return found;
}

static BOOL midi_known(void *handle)
{
	midi_out *output = midi_of(handle);
	if (output)
		LeaveCriticalSection(&output->lock);
	return output != NULL;
}

static BOOL synth_id(UINT_PTR id) { return !id || (UINT)id == MIDI_MAPPER; }

/* Bytes as they would go down a cable: exclusive messages, and short ones whose status may be left out when it repeats. */
static void play_bytes(synth *synth, const BYTE *data, DWORD size)
{
	BYTE status = 0;
	DWORD at = 0;
	while (at < size) {
		if (data[at] == 0xf0) {
			DWORD end = at + 1;
			while (end < size && data[end] != 0xf7)
				++end;
			synth_exclusive(synth, data + at, (end < size ? end + 1 : end) - at);
			at = end + 1;
			continue;
		}
		if (data[at] & 0x80)
			status = data[at++];
		if (status < 0x80 || status >= 0xf0) {
			++at;
			continue;
		}
		const DWORD count = (status & 0xe0) == 0xc0 ? 1 : 2;
		if (at + count > size)
			break;
		synth_message(synth, status | data[at] << 8 | (count == 2 ? data[at + 1] << 16 : 0));
		at += count;
	}
}

/* ----- The stream's events ----- */

static double frames_per_tick(const midi_out *output)
{
	/* A division with its high bit set counts ticks of film frames, otherwise those of a quarter note. */
	if (output->division & 0x8000)
		return (double)MIDI_RATE / ((double)(256 - (output->division >> 8 & 0xff)) * (double)(output->division & 0xff));
	return (double)output->tempo * MIDI_RATE / (1000000.0 * (double)output->division);
}

static void add_report(midi_out *output, UINT message, MIDIHDR *header, DWORD offset)
{
	output->reports[output->report_count++] = (report){message, header, offset};
}

static void finish_first(midi_out *output)
{
	MIDIHDR *header = output->first;
	output->first = header->lpNext;
	if (!output->first)
		output->last = NULL;
	output->offset = 0;
	header->lpNext = NULL;
	header->dwFlags = (header->dwFlags & ~MHDR_INQUEUE) | MHDR_DONE;
	add_report(output, MOM_DONE, header, 0);
}

/* The event at the stream's place, NULL past the end of the buffer or when what is left cannot hold one. */
static const MIDIEVENT *next_event(const midi_out *output, DWORD *size)
{
	const MIDIHDR *header = output->first;
	const DWORD fixed = offsetof(MIDIEVENT, dwParms), left = header->dwBytesRecorded - output->offset;
	if (output->offset >= header->dwBytesRecorded || left < fixed)
		return NULL;
	const MIDIEVENT *event = (const MIDIEVENT *)(header->lpData + output->offset);
	const DWORD length = event->dwEvent & MEVT_F_LONG ? MEVT_EVENTPARM(event->dwEvent) : 0;
	*size = fixed + ((length + 3) & ~3u);
	return length <= left - fixed ? event : NULL;
}

/* Plays the events due now; the frames until the next, at most limit. */
static UINT play_due(midi_out *output, UINT limit)
{
	/* Two reports at the most for an event, its own and its buffer's end. */
	while (output->first && output->report_count + 2 <= REPORTS) {
		DWORD size;
		const MIDIEVENT *event = next_event(output, &size);
		if (!event) {
			finish_first(output);
			continue;
		}
		if (!output->timed) {
			output->until += event->dwDeltaTime * frames_per_tick(output);
			output->timed = TRUE;
		}
		if (output->until >= 1.0)
			return output->until < limit ? (UINT)output->until : limit;
		output->timed = FALSE;
		const DWORD value = MEVT_EVENTPARM(event->dwEvent);
		switch (MEVT_EVENTTYPE(event->dwEvent) & (BYTE)~(MEVT_F_CALLBACK >> 24)) {
		case MEVT_SHORTMSG:
			synth_message(output->synth, value);
			break;
		case MEVT_LONGMSG:
			play_bytes(output->synth, (const BYTE *)event->dwParms, value);
			break;
		case MEVT_TEMPO:
			if (value)
				output->tempo = value;
			break;
		}
		if (event->dwEvent & MEVT_F_CALLBACK)
			add_report(output, MOM_POSITIONCB, output->first, output->offset);
		output->offset += size;
		if (output->offset >= output->first->dwBytesRecorded)
			finish_first(output);
	}
	return limit;
}

/* ----- Rendering ----- */

static float side_volume(DWORD first, DWORD second, BOOL right)
{
	const WORD one = right ? HIWORD(first) : LOWORD(first), other = right ? HIWORD(second) : LOWORD(second);
	return (float)one / 65535.0f * ((float)other / 65535.0f) * master_volume();
}

/* Renders until three periods wait to be played. The engine runs only while something sounds or a stream has events. */
static void render(midi_out *output)
{
	RavenAudioShared *shared = output->shared;
	UINT64 written = load64(&shared->write_frames);
	if (!(output->running && output->first) && !synth_sounding(output->synth)) {
		if (output->started && load64(&shared->position_frames) >= written) {
			RavenAudioStop(output->stream);
			output->started = FALSE;
		}
		return;
	}
	const UINT64 ahead = written - load64(&shared->read_frames);
	const UINT wanted = shared->period_frames * 3 < shared->buffer_frames ? shared->period_frames * 3 : shared->buffer_frames;
	UINT room = ahead < wanted ? wanted - (UINT)ahead : 0;
	const float left = side_volume(output->volume, synth_volume, FALSE), right = side_volume(output->volume, synth_volume, TRUE);
	while (room) {
		UINT frames = room;
		BOOL clocked = output->running && output->first;
		if (clocked) {
			frames = play_due(output, room);
			clocked = output->first != NULL;
			/* With no place for another report the thread tells the program what there is, then comes back. */
			if (output->report_count + 2 > REPORTS)
				break;
		}
		const UINT start = (UINT)(written % shared->buffer_frames);
		if (frames > shared->buffer_frames - start)
			frames = shared->buffer_frames - start;
		synth_render(output->synth, output->ring + start * 2, frames, left, right);
		if (clocked) {
			output->until -= frames;
			output->ticks += frames / frames_per_tick(output);
			output->frames += frames;
		}
		written += frames;
		room -= frames;
	}
	store64(&shared->write_frames, written);
	if (!output->started)
		output->started = RavenAudioStart(output->stream);
}

static void midi_free(midi_out *output)
{
	if (output->stream)
		RavenAudioClose(output->stream);
	if (output->period)
		CloseHandle(output->period);
	if (output->wake)
		CloseHandle(output->wake);
	if (output->synth)
		FREE(output->synth);
	DeleteCriticalSection(&output->lock);
	FREE(output);
}

static DWORD WINAPI midi_main(void *parameter)
{
	midi_out *output = parameter;
	const HANDLE events[2] = {output->period, output->wake};
	report reports[REPORTS];
	for (;;) {
		EnterCriticalSection(&output->lock);
		if (output->closing) {
			const BOOL free_here = output->closed_by_worker;
			LeaveCriticalSection(&output->lock);
			if (free_here) {
				CloseHandle(output->thread);
				midi_free(output);
			}
			return 0;
		}
		render(output);
		const UINT count = output->report_count;
		memcpy(reports, output->reports, count * sizeof *reports);
		output->report_count = 0;
		const BOOL active = output->started;
		LeaveCriticalSection(&output->lock);
		/* The device lives on until this thread leaves, even when a callback closes it. */
		for (UINT index = 0; index < count; ++index) {
			if (reports[index].message == MOM_POSITIONCB)
				reports[index].header->dwOffset = reports[index].offset;
			notify_send(&output->notify, (HANDLE)output, reports[index].message, (DWORD_PTR)reports[index].header, 0);
		}
		if (!count)
			WaitForMultipleObjects(2, events, FALSE, active ? 100 : INFINITE);
	}
}

/* ----- Opening and closing ----- */

static MMRESULT midi_open(midi_out **out, UINT id, DWORD_PTR callback, DWORD_PTR instance, DWORD flags, BOOL sequenced)
{
	static const WAVEFORMATEX format = {WAVE_FORMAT_PCM, 2, MIDI_RATE, MIDI_RATE * 4, 4, 16, 0};
	if (!out)
		return MMSYSERR_INVALPARAM;
	*out = NULL;
	if (!synth_id(id))
		return MMSYSERR_BADDEVICEID;
	midi_out *made = ALLOC(sizeof *made);
	if (!made)
		return MMSYSERR_NOMEM;
	InitializeCriticalSection(&made->lock);
	MMRESULT result = notify_init(&made->notify, callback, instance, flags);
	if (!result) {
		made->period = CreateEventW(NULL, FALSE, FALSE, NULL);
		made->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
		made->synth = ALLOC(synth_size());
		result = made->period && made->wake && made->synth ? MMSYSERR_NOERROR : MMSYSERR_NOMEM;
	}
	if (!result && !(made->stream = RavenAudioOpen(&format, 0, 0, 0, made->period, &made->shared)))
		result = MMSYSERR_ERROR;
	if (!result) {
		made->ring = (short *)((BYTE *)made->shared + RAVEN_AUDIO_DATA_OFFSET);
		made->volume = 0xffffffff;
		made->sequenced = sequenced;
		made->division = 24;
		made->tempo = 500000;
		synth_start(made->synth, MIDI_RATE);
		made->thread = CreateThread(NULL, 64 * 1024, midi_main, made, 0, &made->thread_id);
		result = made->thread ? MMSYSERR_NOERROR : MMSYSERR_NOMEM;
	}
	if (result) {
		midi_free(made);
		return result;
	}
	SetThreadPriority(made->thread, THREAD_PRIORITY_TIME_CRITICAL);
	EnterCriticalSection(&midi_lock);
	made->next = outputs;
	outputs = made;
	LeaveCriticalSection(&midi_lock);
	*out = made;
	notify_send(&made->notify, (HANDLE)made, MOM_OPEN, 0, 0);
	return MMSYSERR_NOERROR;
}

static MMRESULT midi_close(void *handle)
{
	midi_out *output = midi_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	if (output->first) {
		LeaveCriticalSection(&output->lock);
		return MIDIERR_STILLPLAYING;
	}
	if (output->started)
		RavenAudioStop(output->stream);
	output->started = FALSE;
	output->closing = TRUE;
	/* Closed from a callback, the device's own thread frees it once the callback returns. */
	const BOOL on_worker = GetCurrentThreadId() == output->thread_id;
	output->closed_by_worker = on_worker;
	const notify notify = output->notify;
	SetEvent(output->wake);
	LeaveCriticalSection(&output->lock);
	EnterCriticalSection(&midi_lock);
	for (midi_out **link = &outputs; *link; link = &(*link)->next)
		if (*link == output) {
			*link = output->next;
			break;
		}
	LeaveCriticalSection(&midi_lock);
	if (!on_worker) {
		WaitForSingleObject(output->thread, INFINITE);
		CloseHandle(output->thread);
		midi_free(output);
	}
	notify_send(&notify, (HANDLE)handle, MOM_CLOSE, 0, 0);
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiOutOpen(LPHMIDIOUT out, UINT id, DWORD_PTR callback, DWORD_PTR instance, DWORD flags)
{
	return midi_open((midi_out **)out, id, callback, instance, flags, FALSE);
}

EXPORT MMRESULT WINAPI midiOutClose(HMIDIOUT handle) { return midi_close(handle); }

EXPORT MMRESULT WINAPI midiStreamOpen(LPHMIDISTRM out, LPUINT id, DWORD count, DWORD_PTR callback, DWORD_PTR instance, DWORD flags)
{
	if (!id || count != 1)
		return MMSYSERR_INVALPARAM;
	const MMRESULT result = midi_open((midi_out **)out, *id, callback, instance, flags, TRUE);
	if (!result)
		*id = 0;
	return result;
}

EXPORT MMRESULT WINAPI midiStreamClose(HMIDISTRM handle) { return midi_close(handle); }

/* ----- Messages ----- */

EXPORT MMRESULT WINAPI midiOutShortMsg(HMIDIOUT handle, DWORD message)
{
	midi_out *output = midi_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	synth_message(output->synth, message);
	SetEvent(output->wake);
	LeaveCriticalSection(&output->lock);
	return MMSYSERR_NOERROR;
}

/* Marks a buffer ready or no longer so. */
static MMRESULT set_prepared(HMIDIOUT handle, MIDIHDR *header, UINT size, BOOL prepared)
{
	if (!midi_known(handle))
		return MMSYSERR_INVALHANDLE;
	/* Programs of Windows 3.1 pass the structure without its last members. */
	if (!header || size < offsetof(MIDIHDR, dwOffset) || !header->lpData)
		return MMSYSERR_INVALPARAM;
	if (header->dwFlags & MHDR_INQUEUE)
		return MIDIERR_STILLPLAYING;
	if (prepared)
		header->dwFlags = (header->dwFlags & ~MHDR_DONE) | MHDR_PREPARED;
	else
		header->dwFlags &= ~MHDR_PREPARED;
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiOutPrepareHeader(HMIDIOUT handle, LPMIDIHDR header, UINT size) { return set_prepared(handle, header, size, TRUE); }
EXPORT MMRESULT WINAPI midiOutUnprepareHeader(HMIDIOUT handle, LPMIDIHDR header, UINT size) { return set_prepared(handle, header, size, FALSE); }

/* The synthesizer takes the bytes at once, so the buffer is done when the call returns. */
EXPORT MMRESULT WINAPI midiOutLongMsg(HMIDIOUT handle, LPMIDIHDR header, UINT size)
{
	midi_out *output = midi_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	MMRESULT result = MMSYSERR_NOERROR;
	if (!header || size < offsetof(MIDIHDR, dwOffset) || !header->lpData)
		result = MMSYSERR_INVALPARAM;
	else if (!(header->dwFlags & MHDR_PREPARED))
		result = MIDIERR_UNPREPARED;
	else if (header->dwFlags & MHDR_INQUEUE)
		result = MIDIERR_STILLPLAYING;
	if (!result) {
		play_bytes(output->synth, (const BYTE *)header->lpData, header->dwBufferLength);
		header->dwFlags |= MHDR_DONE;
	}
	const notify notify = output->notify;
	SetEvent(output->wake);
	LeaveCriticalSection(&output->lock);
	if (!result)
		notify_send(&notify, (HANDLE)handle, MOM_DONE, (DWORD_PTR)header, 0);
	return result;
}

/* Takes every buffer off the queue, in their order through lpNext, for hand_back once the lock is gone. */
static MIDIHDR *take_queue(midi_out *output)
{
	MIDIHDR *taken = output->first;
	output->first = output->last = NULL;
	output->offset = 0;
	output->timed = FALSE;
	output->until = 0.0;
	return taken;
}

static void hand_back(const notify *notify, HANDLE handle, MIDIHDR *header)
{
	while (header) {
		MIDIHDR *next = header->lpNext;
		header->lpNext = NULL;
		header->dwFlags = (header->dwFlags & ~MHDR_INQUEUE) | MHDR_DONE;
		notify_send(notify, handle, MOM_DONE, (DWORD_PTR)header, 0);
		header = next;
	}
}

static MMRESULT stop(void *handle, BOOL stream_only)
{
	midi_out *output = midi_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	if (stream_only && !output->sequenced) {
		LeaveCriticalSection(&output->lock);
		return MMSYSERR_INVALHANDLE;
	}
	MIDIHDR *taken = take_queue(output);
	output->running = FALSE;
	output->ticks = 0.0;
	output->frames = 0;
	for (DWORD channel = 0; channel < 16; ++channel)
		synth_message(output->synth, 0x40b0 | channel);
	synth_silence(output->synth, FALSE);
	const notify notify = output->notify;
	SetEvent(output->wake);
	LeaveCriticalSection(&output->lock);
	hand_back(&notify, handle, taken);
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiOutReset(HMIDIOUT handle) { return stop(handle, FALSE); }
EXPORT MMRESULT WINAPI midiStreamStop(HMIDISTRM handle) { return stop(handle, TRUE); }

/* ----- The stream ----- */

/* The open stream of a handle, with its lock held. */
static midi_out *stream_of(HMIDISTRM handle)
{
	midi_out *output = midi_of(handle);
	if (output && !output->sequenced) {
		LeaveCriticalSection(&output->lock);
		return NULL;
	}
	return output;
}

EXPORT MMRESULT WINAPI midiStreamOut(HMIDISTRM handle, LPMIDIHDR header, UINT size)
{
	midi_out *output = stream_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	MMRESULT result = MMSYSERR_NOERROR;
	if (!header || size < sizeof *header || !header->lpData || header->dwBytesRecorded > header->dwBufferLength || header->dwBytesRecorded & 3)
		result = MMSYSERR_INVALPARAM;
	else if (!(header->dwFlags & MHDR_PREPARED))
		result = MIDIERR_UNPREPARED;
	else if (header->dwFlags & MHDR_INQUEUE)
		result = MIDIERR_STILLPLAYING;
	if (!result) {
		header->dwFlags = (header->dwFlags & ~MHDR_DONE) | MHDR_INQUEUE | MHDR_ISSTRM;
		header->lpNext = NULL;
		if (output->last)
			output->last->lpNext = header;
		else
			output->first = header;
		output->last = header;
		SetEvent(output->wake);
	}
	LeaveCriticalSection(&output->lock);
	return result;
}

static MMRESULT run(HMIDISTRM handle, BOOL running)
{
	midi_out *output = stream_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	output->running = running;
	if (!running)
		synth_silence(output->synth, FALSE);
	SetEvent(output->wake);
	LeaveCriticalSection(&output->lock);
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiStreamRestart(HMIDISTRM handle) { return run(handle, TRUE); }
EXPORT MMRESULT WINAPI midiStreamPause(HMIDISTRM handle) { return run(handle, FALSE); }

EXPORT MMRESULT WINAPI midiStreamProperty(HMIDISTRM handle, LPBYTE data, DWORD property)
{
	midi_out *output = stream_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	/* MIDIPROPTIMEDIV and MIDIPROPTEMPO are both a size and a number. */
	MIDIPROPTEMPO *value = (MIDIPROPTEMPO *)data;
	DWORD *kept = property & MIDIPROP_TIMEDIV ? &output->division : property & MIDIPROP_TEMPO ? &output->tempo : NULL;
	MMRESULT result = MMSYSERR_NOERROR;
	if (!value || value->cbStruct < sizeof *value || !kept || !(property & MIDIPROP_SET) == !(property & MIDIPROP_GET))
		result = MMSYSERR_INVALPARAM;
	else if (property & MIDIPROP_GET)
		value->dwTempo = *kept;
	else if (!value->dwTempo || (kept == &output->division && (output->running || (value->dwTempo & 0x80ff) == 0x8000)))
		result = MMSYSERR_INVALPARAM;
	else
		*kept = value->dwTempo;
	LeaveCriticalSection(&output->lock);
	return result;
}

EXPORT MMRESULT WINAPI midiStreamPosition(HMIDISTRM handle, LPMMTIME time, UINT size)
{
	midi_out *output = stream_of(handle);
	if (!output)
		return MMSYSERR_INVALHANDLE;
	MMRESULT result = MMSYSERR_NOERROR;
	if (!time || size < sizeof *time)
		result = MMSYSERR_INVALPARAM;
	else if (time->wType == TIME_TICKS)
		time->u.ticks = (DWORD)output->ticks;
	else if (time->wType == TIME_SAMPLES)
		time->u.sample = (DWORD)output->frames;
	else if (time->wType == TIME_MIDI && !(output->division & 0x8000))
		time->u.midi.songptrpos = (DWORD)(output->ticks * 4.0 / output->division);
	else {
		time->wType = TIME_MS;
		time->u.ms = (DWORD)(output->frames * 1000 / MIDI_RATE);
	}
	LeaveCriticalSection(&output->lock);
	return result;
}

/* ----- The device ----- */

EXPORT UINT WINAPI midiOutGetNumDevs(void) { return 1; }

static MMRESULT output_caps(UINT_PTR id, MIDIOUTCAPSW *caps)
{
	if (!synth_id(id) && !midi_known((void *)id))
		return MMSYSERR_BADDEVICEID;
	const BOOL mapper = (UINT)id == MIDI_MAPPER;
	memset(caps, 0, sizeof *caps);
	caps->wMid = MM_MICROSOFT;
	caps->wPid = mapper ? MM_MIDI_MAPPER : MM_MSFT_GENERIC_MIDISYNTH;
	caps->vDriverVersion = 0x0100;
	/* The name programs look for when they choose the synthesizer of the system. */
	lstrcpynW(caps->szPname, mapper ? L"Microsoft MIDI Mapper" : L"Microsoft GS Wavetable Synth", MAXPNAMELEN);
	caps->wTechnology = mapper ? MOD_MAPPER : MOD_SWSYNTH;
	caps->wVoices = caps->wNotes = mapper ? 0 : 64;
	caps->wChannelMask = 0xffff;
	caps->dwSupport = MIDICAPS_VOLUME | MIDICAPS_LRVOLUME | MIDICAPS_STREAM;
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiOutGetDevCapsW(UINT_PTR id, LPMIDIOUTCAPSW caps, UINT size)
{
	MIDIOUTCAPSW full;
	const MMRESULT result = output_caps(id, &full);
	if (result || !caps)
		return result ? result : MMSYSERR_INVALPARAM;
	memcpy(caps, &full, size < sizeof full ? size : sizeof full);
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiOutGetDevCapsA(UINT_PTR id, LPMIDIOUTCAPSA caps, UINT size)
{
	MIDIOUTCAPSW wide;
	const MMRESULT result = output_caps(id, &wide);
	if (result || !caps)
		return result ? result : MMSYSERR_INVALPARAM;
	MIDIOUTCAPSA full = {wide.wMid, wide.wPid, wide.vDriverVersion, "", wide.wTechnology, wide.wVoices, wide.wNotes, wide.wChannelMask, wide.dwSupport};
	ascii_from_wide(full.szPname, sizeof full.szPname, wide.szPname);
	memcpy(caps, &full, size < sizeof full ? size : sizeof full);
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiOutGetVolume(HMIDIOUT handle, LPDWORD volume)
{
	midi_out *output = midi_of(handle);
	if (!output && !synth_id((UINT_PTR)handle))
		return MMSYSERR_INVALHANDLE;
	if (volume)
		*volume = output ? output->volume : synth_volume;
	if (output)
		LeaveCriticalSection(&output->lock);
	return volume ? MMSYSERR_NOERROR : MMSYSERR_INVALPARAM;
}

EXPORT MMRESULT WINAPI midiOutSetVolume(HMIDIOUT handle, DWORD volume)
{
	midi_out *output = midi_of(handle);
	if (!output && !synth_id((UINT_PTR)handle))
		return MMSYSERR_INVALHANDLE;
	if (output) {
		output->volume = volume;
		LeaveCriticalSection(&output->lock);
	} else {
		synth_volume = volume;
	}
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI midiOutGetID(HMIDIOUT handle, LPUINT id)
{
	if (!midi_known(handle))
		return MMSYSERR_INVALHANDLE;
	if (!id)
		return MMSYSERR_INVALPARAM;
	*id = 0;
	return MMSYSERR_NOERROR;
}

/* The synthesizer loads no patches from disk, and it has no messages of its own. */
static MMRESULT not_offered(HMIDIOUT handle) { return midi_known(handle) ? MMSYSERR_NOTSUPPORTED : MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiOutCachePatches(HMIDIOUT handle, UINT bank, LPWORD patches, UINT flags) { return not_offered(handle); }
EXPORT MMRESULT WINAPI midiOutCacheDrumPatches(HMIDIOUT handle, UINT patch, LPWORD keys, UINT flags) { return not_offered(handle); }
EXPORT MMRESULT WINAPI midiOutMessage(HMIDIOUT handle, UINT message, DWORD_PTR first, DWORD_PTR second) { return not_offered(handle); }

EXPORT MMRESULT WINAPI midiOutGetErrorTextW(MMRESULT error, LPWSTR text, UINT size) { return midi_error_text(error, text, size); }
EXPORT MMRESULT WINAPI midiOutGetErrorTextA(MMRESULT error, LPSTR text, UINT size) { return midi_error_text_ascii(error, text, size); }
