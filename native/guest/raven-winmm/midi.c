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
