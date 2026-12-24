/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the media session, which plays topologies one after another. A thread of its own carries out what the program asks
 * for, one command at a time, and handles what sources and sinks say. */
#include "presentation.h"

typedef enum { SET, CLEAR, START, PAUSE, STOP, CLOSE, RATE } command_kind;

typedef struct command {
	struct command *next;
	command_kind kind;
	IMFTopology *topology;
	DWORD flags;
	PROPVARIANT position;
	float rate;
} command;

/* What the thread waits for. */
typedef enum { NOTHING, SOURCES_START, SINKS_PREROLL, SINKS_START, ALL_PAUSE, ALL_STOP, ALL_END } step;

typedef struct waiting {
	struct waiting *next;
	presentation *presentation;
} waiting;

typedef struct {
	IMFMediaSession face;
	IMFGetService services;
	IMFRateControl control;
	IMFRateSupport support;
	LONG references;
	/* For the commands, the closing and `current`, which only the thread changes. */
	CRITICAL_SECTION lock;
	command *first, *last;
	IMFMediaEventQueue *events;
	IMFPresentationClock *clock;
	mailbox *box;
	HANDLE thread;
	BOOL shut;
	/* The rest is the thread's. */
	presentation *current;
	waiting *next;
	MFCLOCK_STATE state;
	step step;
	LONGLONG offset;
	/* The command that is carried out, by the event that ends it; none for what the session does by itself. */
	MediaEventType answer;
} session;

/* ---- telling the program ---- */

static void say(session *self, MediaEventType type, HRESULT status) { IMFMediaEventQueue_QueueEventParamVar(self->events, type, &GUID_NULL, status, NULL); }

static void say_topology(session *self, MediaEventType type, HRESULT status, IMFTopology *topology, UINT32 state)
{
	IMFMediaEvent *event;
	PROPVARIANT value;
	value.vt = topology ? VT_UNKNOWN : VT_EMPTY;
	value.punkVal = (IUnknown *)topology;
	if (FAILED(MFCreateMediaEvent(type, &GUID_NULL, status, &value, &event)))
		return;
	if (type == MESessionTopologyStatus)
		IMFMediaEvent_SetUINT32(event, &MF_EVENT_TOPOLOGY_STATUS, state);
	IMFMediaEventQueue_QueueEvent(self->events, event);
	IMFMediaEvent_Release(event);
}

static void say_started(session *self, HRESULT status)
{
	IMFMediaEvent *event;
	if (FAILED(MFCreateMediaEvent(MESessionStarted, &GUID_NULL, status, NULL, &event)))
		return;
	IMFMediaEvent_SetUINT64(event, &MF_EVENT_PRESENTATION_TIME_OFFSET, 0);
	IMFMediaEventQueue_QueueEvent(self->events, event);
	IMFMediaEvent_Release(event);
}

/* Ends the command that is carried out. */
static void answer(session *self, HRESULT status)
{
	const MediaEventType type = self->answer;
	self->answer = MEUnknown;
	self->step = NOTHING;
	if (type == MESessionStarted)
		say_started(self, status);
	else if (type != MEUnknown)
		say(self, type, status);
	else if (FAILED(status))
		say(self, MEError, status);
}

/* ---- the current presentation ---- */

static BOOL is_output(const element *each) { return each->kind == MF_TOPOLOGY_OUTPUT_NODE; }

static void unready(session *self, BOOL sources, BOOL sinks)
{
	presentation *const played = self->current;
	DWORD index;
	for (index = 0; index < played->origin_count; ++index)
		played->origins[index].ready = !sources;
	for (index = 0; index < played->count; ++index)
		played->elements[index].ready = !sinks || !is_output(&played->elements[index]);
}

static BOOL all_ready(const session *self)
{
	const presentation *const played = self->current;
	DWORD index;
	for (index = 0; index < played->origin_count; ++index)
		if (!played->origins[index].ready)
			return FALSE;
	for (index = 0; index < played->count; ++index)
		if (!played->elements[index].ready)
			return FALSE;
	return TRUE;
}

static void drop_current(session *self)
{
	presentation *old;
	DWORD index;
	EnterCriticalSection(&self->lock);
	old = self->current;
	self->current = NULL;
	LeaveCriticalSection(&self->lock);
	if (!old)
		return;
	if (self->state != MFCLOCK_STATE_STOPPED) {
		IMFPresentationClock_Stop(self->clock);
		for (index = 0; index < old->origin_count; ++index)
			IMFMediaSource_Stop(old->origins[index].source);
		self->state = MFCLOCK_STATE_STOPPED;
	}
	free_presentation(old);
}

static HRESULT set_clocks(session *self, presentation *played)
{
	IMFPresentationTimeSource *time = played->time;
	DWORD index;
	HRESULT status = S_OK;
	if (time)
		IMFPresentationTimeSource_AddRef(time);
	else
		status = MFCreateSystemTimeSource(&time);
	if (SUCCEEDED(status)) {
		status = IMFPresentationClock_SetTimeSource(self->clock, time);
		IMFPresentationTimeSource_Release(time);
	}
	for (index = 0; SUCCEEDED(status) && index < played->count; ++index)
		if (played->elements[index].leads)
			status = IMFMediaSink_SetPresentationClock(played->elements[index].sink, self->clock);
	return status;
}

static HRESULT make_current(session *self, presentation *played)
{
	const HRESULT status = set_clocks(self, played);
	if (FAILED(status)) {
		free_presentation(played);
		return status;
	}
	EnterCriticalSection(&self->lock);
	self->current = played;
	LeaveCriticalSection(&self->lock);
	say_topology(self, MESessionTopologyStatus, S_OK, played->topology, MF_TOPOSTATUS_READY);
	return S_OK;
}

static BOOL take_next(session *self)
{
	waiting *const next = self->next;
	HRESULT status;
	if (!next)
		return FALSE;
	self->next = next->next;
	status = make_current(self, next->presentation);
	LocalFree(next);
	if (FAILED(status))
		say(self, MEError, status);
	return SUCCEEDED(status);
}

static void drop_waiting(session *self)
{
	while (self->next) {
		waiting *const old = self->next;
		self->next = old->next;
		free_presentation(old->presentation);
		LocalFree(old);
	}
}

/* ---- the steps ---- */

static void go_on(session *self);

static void start_sinks(session *self)
{
	HRESULT status;
	unready(self, FALSE, TRUE);
	self->step = SINKS_START;
	if (FAILED(status = IMFPresentationClock_Start(self->clock, self->offset)))
		answer(self, status);
}

static void preroll_sinks(session *self)
{
	presentation *const played = self->current;
	DWORD index, other;
	unready(self, FALSE, FALSE);
	self->step = SINKS_PREROLL;
	for (index = 0; index < played->count; ++index) {
		element *const each = &played->elements[index];
		IMFMediaSinkPreroll *preroll;
		DWORD traits = 0;
		if (!each->leads || FAILED(IMFMediaSink_GetCharacteristics(each->sink, &traits)) || !(traits & MEDIASINK_CAN_PREROLL) ||
			FAILED(IMFMediaSink_QueryInterface(each->sink, &IID_IMFMediaSinkPreroll, (void **)&preroll)))
			continue;
		if (SUCCEEDED(IMFMediaSinkPreroll_NotifyPreroll(preroll, self->offset)))
			for (other = 0; other < played->count; ++other)
				if (played->elements[other].sink == each->sink)
					played->elements[other].ready = FALSE;
		IMFMediaSinkPreroll_Release(preroll);
	}
	go_on(self);
}

static void begin_start(session *self, const PROPVARIANT *position, MediaEventType told)
{
	presentation *const played = self->current;
	const BOOL moves = position->vt != VT_EMPTY, resumes = self->state == MFCLOCK_STATE_PAUSED && !moves;
	HRESULT status = S_OK;
	DWORD index;
	self->answer = told;
	if (!played || (moves && position->vt != VT_I8)) {
		answer(self, played ? MF_E_UNSUPPORTED_TIME_FORMAT : MF_E_INVALIDREQUEST);
		return;
	}
	if (self->state == MFCLOCK_STATE_RUNNING) {
		if (!moves) {
			answer(self, S_OK);
			return;
		}
		IMFPresentationClock_Pause(self->clock);
		self->state = MFCLOCK_STATE_PAUSED;
	}
	if (!resumes)
		flush_presentation(played);
	self->offset = moves ? position->hVal.QuadPart : resumes ? PRESENTATION_CURRENT_POSITION : 0;
	unready(self, TRUE, FALSE);
	self->step = SOURCES_START;
	for (index = 0; SUCCEEDED(status) && index < played->origin_count; ++index)
		status = IMFMediaSource_Start(played->origins[index].source, played->origins[index].descriptor, &GUID_NULL, position);
	if (FAILED(status))
		answer(self, status);
}

/* Has the clock and the sources pause or stop, and waits until all have. */
static void begin_halt(session *self, step step, MediaEventType told)
{
	presentation *const played = self->current;
	DWORD index, traits;
	self->answer = told;
	if (!played || self->state == MFCLOCK_STATE_STOPPED) {
		answer(self, step == ALL_PAUSE ? MF_E_SESSION_PAUSEWHILESTOPPED : S_OK);
		return;
	}
	if (step == ALL_PAUSE && self->state == MFCLOCK_STATE_PAUSED) {
		answer(self, S_OK);
		return;
	}
	unready(self, TRUE, TRUE);
	self->step = step;
	if (step == ALL_PAUSE)
		IMFPresentationClock_Pause(self->clock);
	else
		IMFPresentationClock_Stop(self->clock);
	for (index = 0; index < played->origin_count; ++index) {
		origin *const from = &played->origins[index];
		if (step != ALL_PAUSE)
			from->ready = FAILED(IMFMediaSource_Stop(from->source));
		else
			from->ready = FAILED(IMFMediaSource_GetCharacteristics(from->source, &traits)) || !(traits & MFMEDIASOURCE_CAN_PAUSE) ||
				FAILED(IMFMediaSource_Pause(from->source));
	}
	go_on(self);
}

/* Everything of the presentation has been shown: the next one follows, or the session has ended. */
static void end_current(session *self)
{
	static const PROPVARIANT from_start = {.vt = VT_EMPTY};
	say_topology(self, MESessionTopologyStatus, S_OK, self->current->topology, MF_TOPOSTATUS_ENDED);
	answer(self, S_OK);
	if (self->next) {
		drop_current(self);
		if (take_next(self))
			begin_start(self, &from_start, MEUnknown);
	} else
		say(self, MESessionEnded, S_OK);
}

/* Takes the next step when all have done the last one. */
static void go_on(session *self)
{
	if (self->step == NOTHING || !all_ready(self))
		return;
	switch (self->step) {
	case SOURCES_START:
		if (self->offset == PRESENTATION_CURRENT_POSITION)
			start_sinks(self);
		else
			preroll_sinks(self);
		break;
	case SINKS_PREROLL:
		start_sinks(self);
		break;
	case SINKS_START:
		self->state = MFCLOCK_STATE_RUNNING;
		say_topology(self, MESessionTopologyStatus, S_OK, self->current->topology, MF_TOPOSTATUS_STARTED_SOURCE);
		answer(self, S_OK);
		break;
	case ALL_PAUSE:
		self->state = MFCLOCK_STATE_PAUSED;
		answer(self, S_OK);
		break;
	default:
		self->state = MFCLOCK_STATE_STOPPED;
		flush_presentation(self->current);
		if (self->step == ALL_END)
			end_current(self);
		else
			answer(self, S_OK);
	}
}

/* ---- what sources and sinks say ---- */

static void hear_origin(session *self, origin *from, MediaEventType type, HRESULT status, IMFMediaEvent *event)
{
	PROPVARIANT value;
	switch (type) {
	case MENewStream:
	case MEUpdatedStream:
		PropVariantInit(&value);
		if (SUCCEEDED(IMFMediaEvent_GetValue(event, &value)) && value.vt == VT_UNKNOWN && value.punkVal)
			attach_stream(self->current, from, value.punkVal);
		PropVariantClear(&value);
		break;
	case MESourceStarted:
	case MESourceSeeked:
		from->ready |= self->step == SOURCES_START;
		break;
	case MESourcePaused:
		from->ready |= self->step == ALL_PAUSE;
		break;
	case MESourceStopped:
		from->ready |= self->step == ALL_STOP || self->step == ALL_END;
		break;
	case MEEndOfPresentation:
		say(self, type, status);
		break;
	default:
		break;
	}
}

static void hear_output(session *self, element *output, MediaEventType type, HRESULT status, IMFMediaEvent *event)
{
	switch (type) {
	case MEStreamSinkRequestSample:
		ask_for_sample(self->current, output);
		break;
	case MEStreamSinkPrerolled:
		output->ready |= self->step == SINKS_PREROLL;
		break;
	case MEStreamSinkStarted:
		output->ready |= self->step == SINKS_START;
		break;
	case MEStreamSinkPaused:
		output->ready |= self->step == ALL_PAUSE;
		break;
	case MEStreamSinkStopped:
		output->ready |= self->step == ALL_STOP || self->step == ALL_END;
		break;
	case MEStreamSinkMarker:
		output->done |= SUCCEEDED(status);
		break;
	default:
		break;
	}
}

static void hear(session *self, const letter *heard)
{
	void *const subject = subject_of(heard->from);
	presentation *const played = self->current;
	MediaEventType type = MEUnknown;
	HRESULT status = S_OK;
	if (!subject || !played)
		return;
	IMFMediaEvent_GetType(heard->event, &type);
	IMFMediaEvent_GetStatus(heard->event, &status);
	if ((origin *)subject >= played->origins && (origin *)subject < played->origins + played->origin_count)
		hear_origin(self, subject, type, status, heard->event);
	else if ((element *)subject >= played->elements && (element *)subject < played->elements + played->count) {
		if (is_output(subject))
			hear_output(self, subject, type, status, heard->event);
		else
			handle_stream(played, subject, type, heard->event);
	} else
		/* A presentation that waits for its turn. */
		return;
	if (SUCCEEDED(played->failure) && FAILED(status) && type != MEStreamSinkMarker)
		played->failure = status;
	if (FAILED(played->failure)) {
		status = played->failure;
		played->failure = S_OK;
		if (self->step != NOTHING && self->answer != MEUnknown)
			answer(self, status);
		else
			say(self, MEError, status);
		return;
	}
	go_on(self);
}

/* ---- commands ---- */

static void set_topology(session *self, command *given)
{
	static const PROPVARIANT from_start = {.vt = VT_EMPTY};
	const BOOL ran = self->state == MFCLOCK_STATE_RUNNING;
	presentation *made;
	waiting *entry, **at;
	TOPOID id = 0;
	HRESULT status = S_OK;
	if (given->flags & MFSESSION_SETTOPOLOGY_CLEAR_CURRENT) {
		if (given->topology)
			IMFTopology_GetTopologyID(given->topology, &id);
		if (self->current && (!given->topology || self->current->id == id))
			drop_current(self);
		if (!self->current)
			take_next(self);
		say_topology(self, MESessionTopologySet, S_OK, given->topology, 0);
		return;
	}
	if (FAILED(status = make_presentation(given->topology, given->flags & MFSESSION_SETTOPOLOGY_NORESOLUTION, self->box, &made))) {
		say_topology(self, MESessionTopologySet, status, given->topology, 0);
		return;
	}
	if (self->current && !(given->flags & MFSESSION_SETTOPOLOGY_IMMEDIATE)) {
		if (!(entry = LocalAlloc(LPTR, sizeof *entry))) {
			free_presentation(made);
			status = E_OUTOFMEMORY;
		} else {
			entry->presentation = made;
			for (at = &self->next; *at; at = &(*at)->next)
				;
			*at = entry;
		}
		say_topology(self, MESessionTopologySet, status, given->topology, 0);
		return;
	}
	if (given->flags & MFSESSION_SETTOPOLOGY_IMMEDIATE)
		drop_waiting(self);
	drop_current(self);
	say_topology(self, MESessionTopologySet, S_OK, made->topology, 0);
	if (FAILED(status = make_current(self, made)))
		say(self, MEError, status);
	else if (ran)
		begin_start(self, &from_start, MEUnknown);
}

static void set_rate(session *self, float rate)
{
	IMFRateControl *control;
	IMFMediaEvent *event;
	PROPVARIANT value;
	HRESULT status = IMFPresentationClock_QueryInterface(self->clock, &IID_IMFRateControl, (void **)&control);
	if (SUCCEEDED(status)) {
		/* Without a topology there is nothing the rate could not suit. */
		status = self->current || rate != 1.0f ? IMFRateControl_SetRate(control, FALSE, rate) : S_OK;
		IMFRateControl_Release(control);
	}
	value.vt = VT_R4;
	value.fltVal = rate;
	if (SUCCEEDED(MFCreateMediaEvent(MESessionRateChanged, &GUID_NULL, status, &value, &event))) {
		IMFMediaEventQueue_QueueEvent(self->events, event);
		IMFMediaEvent_Release(event);
	}
}

static void carry_out(session *self, command *given)
{
	switch (given->kind) {
	case SET:
		set_topology(self, given);
		break;
	case CLEAR:
		drop_waiting(self);
		say(self, MESessionTopologiesCleared, S_OK);
		break;
	case START:
		begin_start(self, &given->position, MESessionStarted);
		break;
	case PAUSE:
		begin_halt(self, ALL_PAUSE, MESessionPaused);
		break;
	case STOP:
		begin_halt(self, ALL_STOP, MESessionStopped);
		break;
	case RATE:
		set_rate(self, given->rate);
		break;
	case CLOSE:
		drop_waiting(self);
		drop_current(self);
		say(self, MESessionClosed, S_OK);
		break;
	}
}

static command *take_command(session *self)
{
	command *taken;
	EnterCriticalSection(&self->lock);
	if ((taken = self->first) && !(self->first = taken->next))
		self->last = NULL;
	LeaveCriticalSection(&self->lock);
	return taken;
}

static void free_command(command *old)
{
	if (old->topology)
		IMFTopology_Release(old->topology);
	PropVariantClear(&old->position);
	LocalFree(old);
}

static DWORD WINAPI run(void *argument)
{
	session *const self = argument;
	const BOOL entered = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
	while (!*(volatile BOOL *)&self->shut) {
		command *given;
		letter heard;
		/* What the program asked for goes first: a busy presentation always has another letter. */
		if (self->step == NOTHING && self->state == MFCLOCK_STATE_RUNNING && has_ended(self->current))
			begin_halt(self, ALL_END, MEUnknown);
		else if (self->step == NOTHING && (given = take_command(self))) {
			carry_out(self, given);
			free_command(given);
		} else if (take_letter(self->box, &heard)) {
			hear(self, &heard);
			IMFMediaEvent_Release(heard.event);
			release_listener(heard.from);
		} else
			wait_mailbox(self->box);
	}
	drop_waiting(self);
	drop_current(self);
	if (entered)
		CoUninitialize();
	return 0;
}

/* ---- the session ---- */

static ULONG reference(session *self) { return (ULONG)InterlockedIncrement(&self->references); }

static HRESULT shut_down(session *self)
{
	IMFShutdown *shutdown;
	command *left;
	BOOL was_shut;
	EnterCriticalSection(&self->lock);
	was_shut = self->shut;
	self->shut = TRUE;
	LeaveCriticalSection(&self->lock);
	if (was_shut)
		return MF_E_SHUTDOWN;
	if (self->thread) {
		ring_mailbox(self->box);
		WaitForSingleObject(self->thread, INFINITE);
		CloseHandle(self->thread);
	}
	while ((left = take_command(self)))
		free_command(left);
	if (self->clock && SUCCEEDED(IMFPresentationClock_QueryInterface(self->clock, &IID_IMFShutdown, (void **)&shutdown))) {
		IMFShutdown_Shutdown(shutdown);
		IMFShutdown_Release(shutdown);
	}
	if (self->events)
		IMFMediaEventQueue_Shutdown(self->events);
	return S_OK;
}

static ULONG release(session *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	shut_down(self);
	if (self->box)
		close_mailbox(self->box);
	if (self->clock)
		IMFPresentationClock_Release(self->clock);
	if (self->events)
		IMFMediaEventQueue_Release(self->events);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

static HRESULT query(session *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFMediaEventGenerator) || same(iid, &IID_IMFMediaSession) ? (void *)&self->face :
		same(iid, &IID_IMFGetService) ? (void *)&self->services :
		same(iid, &IID_IMFRateControl) ? (void *)&self->control :
		same(iid, &IID_IMFRateSupport) ? (void *)&self->support : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

static HRESULT put(session *self, command_kind kind, IMFTopology *topology, DWORD flags, const PROPVARIANT *position, float rate)
{
	command *const added = LocalAlloc(LPTR, sizeof *added);
	HRESULT status = S_OK;
	if (!added)
		return E_OUTOFMEMORY;
	added->kind = kind;
	added->flags = flags;
	added->rate = rate;
	if ((added->topology = topology))
		IMFTopology_AddRef(topology);
	if (position)
		status = PropVariantCopy(&added->position, position);
	EnterCriticalSection(&self->lock);
	if (self->shut)
		status = MF_E_SHUTDOWN;
	if (SUCCEEDED(status)) {
		if (self->last)
			self->last->next = added;
		else
			self->first = added;
		self->last = added;
	}
	LeaveCriticalSection(&self->lock);
	if (FAILED(status))
		free_command(added);
	else
		ring_mailbox(self->box);
	return status;
}

FACE_OF(session, IMFMediaSession, face, query)
EVENTS(IMFMediaSession, face, events)

static HRESULT WINAPI face_set_topology(IMFMediaSession *self, DWORD flags, IMFTopology *topology)
{
	if (!topology && !(flags & MFSESSION_SETTOPOLOGY_CLEAR_CURRENT))
		return E_INVALIDARG;
	return put(of_face(self), SET, topology, flags, NULL, 0);
}

static HRESULT WINAPI face_clear(IMFMediaSession *self) { return put(of_face(self), CLEAR, NULL, 0, NULL, 0); }

static HRESULT WINAPI face_start(IMFMediaSession *self, const GUID *format, const PROPVARIANT *position)
{
	if (!position)
		return E_INVALIDARG;
	if (format && !same(format, &GUID_NULL))
		return MF_E_UNSUPPORTED_TIME_FORMAT;
	return put(of_face(self), START, NULL, 0, position, 0);
}

static HRESULT WINAPI face_pause(IMFMediaSession *self) { return put(of_face(self), PAUSE, NULL, 0, NULL, 0); }
static HRESULT WINAPI face_stop(IMFMediaSession *self) { return put(of_face(self), STOP, NULL, 0, NULL, 0); }
static HRESULT WINAPI face_close(IMFMediaSession *self) { return put(of_face(self), CLOSE, NULL, 0, NULL, 0); }
static HRESULT WINAPI face_shutdown(IMFMediaSession *self) { return shut_down(of_face(self)); }

static HRESULT WINAPI face_clock(IMFMediaSession *self, IMFClock **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (of_face(self)->shut)
		return MF_E_SHUTDOWN;
	return IMFPresentationClock_QueryInterface(of_face(self)->clock, &IID_IMFClock, (void **)out);
}

static HRESULT WINAPI face_capabilities(IMFMediaSession *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = MFSESSIONCAP_START | MFSESSIONCAP_SEEK | MFSESSIONCAP_PAUSE;
	return of_face(self)->shut ? MF_E_SHUTDOWN : S_OK;
}

static HRESULT WINAPI face_full_topology(IMFMediaSession *face, DWORD flags, TOPOID id, IMFTopology **out)
{
	session *const self = of_face(face);
	HRESULT status = MF_E_INVALIDREQUEST;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	if (self->shut)
		status = MF_E_SHUTDOWN;
	else if (self->current && (flags & MFSESSION_GETFULLTOPOLOGY_CURRENT || self->current->id == id)) {
		*out = self->current->topology;
		IMFTopology_AddRef(*out);
		status = S_OK;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static IMFMediaSessionVtbl face_table = {
	face_query, face_reference, face_release, face_get_event, face_begin_event, face_end_event, face_queue_event, face_set_topology, face_clear, face_start,
	face_pause, face_stop, face_close, face_shutdown, face_clock, face_capabilities, face_full_topology
};

/* ---- its services ---- */

FACE_OF(session, IMFGetService, services, query)

/* The session's own, else those of the first sink that has it. */
static HRESULT WINAPI services_get(IMFGetService *face, REFGUID service, REFIID iid, void **out)
{
	session *const self = of_services(face);
	HRESULT status = MF_E_UNSUPPORTED_SERVICE;
	DWORD index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (same(service, &MF_RATE_CONTROL_SERVICE))
		return query(self, iid, out);
	EnterCriticalSection(&self->lock);
	for (index = 0; self->current && FAILED(status) && index < self->current->count; ++index)
		if (self->current->elements[index].leads)
			status = MFGetService((IUnknown *)self->current->elements[index].sink, service, iid, out);
	LeaveCriticalSection(&self->lock);
	return status;
}

static IMFGetServiceVtbl services_table = {services_query, services_reference, services_release, services_get};

FACE_OF(session, IMFRateControl, control, query)

static HRESULT WINAPI control_set(IMFRateControl *self, WINBOOL thin, float rate)
{
	if (thin)
		return MF_E_THINNING_UNSUPPORTED;
	return rate < 0 ? MF_E_REVERSE_UNSUPPORTED : put(of_control(self), RATE, NULL, 0, NULL, rate);
}

static HRESULT WINAPI control_get(IMFRateControl *self, WINBOOL *thin, float *rate)
{
	IMFRateControl *control;
	HRESULT status = IMFPresentationClock_QueryInterface(of_control(self)->clock, &IID_IMFRateControl, (void **)&control);
	if (SUCCEEDED(status)) {
		status = IMFRateControl_GetRate(control, thin, rate);
		IMFRateControl_Release(control);
	}
	return status;
}

static IMFRateControlVtbl control_table = {control_query, control_reference, control_release, control_set, control_get};

FACE_OF(session, IMFRateSupport, support, query)

/* The sound that gives the time is played as it is; anything else goes by the clock. */
static BOOL keeps_rate(session *self)
{
	BOOL keeps;
	EnterCriticalSection(&self->lock);
	keeps = self->current && self->current->time;
	LeaveCriticalSection(&self->lock);
	return keeps;
}

static HRESULT limit(session *self, MFRATE_DIRECTION direction, WINBOOL thin, float otherwise, float *out)
{
	if (!out)
		return E_POINTER;
	if (thin)
		return MF_E_THINNING_UNSUPPORTED;
	if (direction == MFRATE_REVERSE)
		return MF_E_REVERSE_UNSUPPORTED;
	*out = keeps_rate(self) ? 1.0f : otherwise;
	return S_OK;
}

static HRESULT WINAPI support_slowest(IMFRateSupport *self, MFRATE_DIRECTION direction, WINBOOL thin, float *out)
{
	return limit(of_support(self), direction, thin, 0.125f, out);
}

static HRESULT WINAPI support_fastest(IMFRateSupport *self, MFRATE_DIRECTION direction, WINBOOL thin, float *out)
{
	return limit(of_support(self), direction, thin, 8.0f, out);
}

static HRESULT WINAPI support_is(IMFRateSupport *self, WINBOOL thin, float rate, float *nearest)
{
	const BOOL keeps = keeps_rate(of_support(self));
	const float least = keeps ? 1.0f : 0.125f, most = keeps ? 1.0f : 8.0f;
	if (nearest)
		*nearest = rate < least ? least : rate > most ? most : rate;
	if (thin)
		return MF_E_THINNING_UNSUPPORTED;
	if (rate < 0)
		return MF_E_REVERSE_UNSUPPORTED;
	return rate < least || rate > most ? MF_E_UNSUPPORTED_RATE : S_OK;
}

static IMFRateSupportVtbl support_table = {support_query, support_reference, support_release, support_slowest, support_fastest, support_is};

/* ---- making one ---- */

EXPORT HRESULT WINAPI MFCreateMediaSession(IMFAttributes *configuration, IMFMediaSession **out)
{
	session *self;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(self = LocalAlloc(LPTR, sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &face_table;
	self->services.lpVtbl = &services_table;
	self->control.lpVtbl = &control_table;
	self->support.lpVtbl = &support_table;
	self->references = 1;
	self->state = MFCLOCK_STATE_STOPPED;
	InitializeCriticalSection(&self->lock);
	if (SUCCEEDED(status = MFCreateEventQueue(&self->events)) && SUCCEEDED(status = MFCreatePresentationClock(&self->clock)) &&
		SUCCEEDED(status = make_mailbox(&self->box)) && !(self->thread = CreateThread(NULL, 0, run, self, 0, NULL)))
		status = HRESULT_FROM_WIN32(GetLastError());
	if (FAILED(status)) {
		release(self);
		return status;
	}
	*out = &self->face;
	return S_OK;
}

/* There is no protected process: the session is one of this process, as it is for media that needs no protection. */
EXPORT HRESULT WINAPI MFCreatePMPMediaSession(DWORD flags, IMFAttributes *configuration, IMFMediaSession **out, IMFActivate **enabler)
{
	if (enabler)
		*enabler = NULL;
	return MFCreateMediaSession(configuration, out);
}
