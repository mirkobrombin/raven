/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The reader that plays a file: a thread hands the samples to the program's callback as their time comes, or as the program's clock says. */
#include "wmvcore.h"

enum { MOST_COMMANDS = 16, MOST_TIMERS = 16 };

typedef enum { DO_NOTHING, DO_START, DO_STOP, DO_PAUSE, DO_RESUME } action;

typedef struct {
	action action;
	QWORD from;
	LONGLONG duration;
	float rate;
	void *context;
} command;

typedef struct {
	DWORD id;
	QWORD when;
	void *context;
} timer;

typedef struct {
	IWMReader face;
	IWMReaderAdvanced6 advanced;
	IWMReaderStreamClock clock;
	IWMReaderTypeNegotiation negotiation;
	LONG references;
	/* Guards all that follows. The callback is never called under it. */
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE changed;
	/* Set while a command waits, so that the thread does not wait for the host instead. */
	HANDLE commanded;
	film film;
	WCHAR *name;
	IWMReaderCallback *callback;
	IWMReaderCallbackAdvanced *more;
	void *context;
	HANDLE thread;
	DWORD thread_id;
	/* A thread leaves once the number is no longer its own; the last one may have to free the reader. */
	ULONG turn;
	BOOL orphan;
	command commands[MOST_COMMANDS];
	DWORD command_count;
	timer timers[MOST_TIMERS];
	DWORD last_timer;
	BOOL playing, paused, finished;
	/* Where the clock stood at a tick of the machine's own, and how fast it goes. */
	QWORD base;
	ULONGLONG ticks;
	float rate;
	BOOL bounded, user_clock, told_time, manual, selection_calls, log_id;
	QWORD user_time;
	WMT_PLAY_MODE mode;
} reader;

static reader *of_advanced(IWMReaderAdvanced6 *face) { return CONTAINING_RECORD(face, reader, advanced); }
static reader *of_clock(IWMReaderStreamClock *face) { return CONTAINING_RECORD(face, reader, clock); }
static reader *of_negotiation(IWMReaderTypeNegotiation *face) { return CONTAINING_RECORD(face, reader, negotiation); }

static HRESULT entered(reader *self)
{
	EnterCriticalSection(&self->lock);
	if (self->film.opened)
		return S_OK;
	LeaveCriticalSection(&self->lock);
	return NS_E_INVALID_REQUEST;
}
static HRESULT left(reader *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}
/* Answers with what `said` says of the open file. */
#define WITH_FILM(reader_of, said) \
	reader *const self = reader_of; \
	const HRESULT status = entered(self); \
	return FAILED(status) ? status : left(self, said)

/* ---- the clock ---- */

static ULONGLONG ticks_now(void)
{
	LARGE_INTEGER count, rate;
	QueryPerformanceCounter(&count);
	QueryPerformanceFrequency(&rate);
	return count.QuadPart / rate.QuadPart * 10000000 + count.QuadPart % rate.QuadPart * 10000000 / rate.QuadPart;
}
static QWORD clock_now(const reader *self)
{
	if (self->user_clock)
		return self->user_time;
	return !self->playing || self->paused ? self->base : self->base + (QWORD)((double)(ticks_now() - self->ticks) * self->rate);
}
/* Goes on from a time, or stands there while nothing plays. */
static void set_clock(reader *self, QWORD time)
{
	self->base = time;
	self->ticks = ticks_now();
}
/* Milliseconds until the clock is there; the program's own clock says itself when it is. */
static DWORD wait_until(const reader *self, QWORD time)
{
	const QWORD now = clock_now(self);
	if (self->user_clock || !self->playing || self->paused)
		return INFINITE;
	return time <= now ? 0 : (DWORD)min((double)(time - now) / self->rate / 10000 + 1, 1000000);
}

/* ---- the thread ---- */

static void tell(reader *self, WMT_STATUS what, HRESULT status, WMT_ATTR_DATATYPE type, void *value)
{
	DWORD zero = 0;
	IWMReaderCallback *callback;
	void *context;
	EnterCriticalSection(&self->lock);
	callback = self->callback;
	context = self->context;
	if (callback)
		IWMReaderCallback_AddRef(callback);
	LeaveCriticalSection(&self->lock);
	if (!callback)
		return;
	IWMReaderCallback_OnStatus(callback, what, status, value ? type : WMT_TYPE_DWORD, value ? value : (BYTE *)&zero, context);
	IWMReaderCallback_Release(callback);
}

static HRESULT plain_buffer(void *context, stream *from, DWORD output, DWORD size, INSSBuffer **out) { return make_buffer(size, out); }

/* Moves a sample into a buffer of the program, when it wants to bring them. */
static HRESULT into_own_buffer(IWMReaderCallbackAdvanced *more, sample *item, BOOL stored, void *context)
{
	INSSBuffer *own = NULL;
	BYTE *from, *to;
	DWORD size, room;
	HRESULT status;
	INSSBuffer_GetBufferAndLength(item->buffer, &from, &size);
	status = stored ? IWMReaderCallbackAdvanced_AllocateForStream(more, item->stream->number, size, &own, context) :
		IWMReaderCallbackAdvanced_AllocateForOutput(more, item->output, size, &own, context);
	if (FAILED(status) || !own)
		return FAILED(status) ? status : E_FAIL;
	if (SUCCEEDED(status = INSSBuffer_GetMaxLength(own, &room)) && room < size)
		status = NS_E_SDK_BUFFERTOOSMALL;
	if (SUCCEEDED(status) && SUCCEEDED(status = INSSBuffer_GetBuffer(own, &to))) {
		memcpy(to, from, size);
		status = INSSBuffer_SetLength(own, size);
	}
	if (FAILED(status)) {
		INSSBuffer_Release(own);
		return status;
	}
	INSSBuffer_Release(item->buffer);
	item->buffer = own;
	return S_OK;
}

/* Hands over a sample; the lock is held before and after, but not during the call. */
static void deliver(reader *self, sample *item)
{
	const BOOL stored = item->stream->compressed, own = item->stream->own_buffers[stored];
	IWMReaderCallback *const callback = self->callback;
	IWMReaderCallbackAdvanced *const more = self->more;
	void *const context = self->context;
	const WORD number = item->stream->number;
	IWMReaderCallback_AddRef(callback);
	if (more)
		IWMReaderCallbackAdvanced_AddRef(more);
	LeaveCriticalSection(&self->lock);
	if (!more || !own || SUCCEEDED(into_own_buffer(more, item, stored, context))) {
		if (stored && more)
			IWMReaderCallbackAdvanced_OnStreamSample(more, number, item->time, item->duration, item->flags, item->buffer, context);
		else if (!stored)
			IWMReaderCallback_OnSample(callback, item->output, item->time, item->duration, item->flags, item->buffer, context);
	}
	INSSBuffer_Release(item->buffer);
	if (more)
		IWMReaderCallbackAdvanced_Release(more);
	IWMReaderCallback_Release(callback);
	EnterCriticalSection(&self->lock);
}

/* All of these are called with the lock held, leave it for what they tell the program, and answer with it held again. */
static void tell_unlocked(reader *self, WMT_STATUS what, HRESULT status, WMT_ATTR_DATATYPE type, void *value)
{
	LeaveCriticalSection(&self->lock);
	tell(self, what, status, type, value);
	EnterCriticalSection(&self->lock);
}

static void obey(reader *self, const command *order)
{
	switch (order->action) {
	case DO_START:
		film_range(&self->film, order->from, order->duration);
		self->context = order->context;
		self->rate = order->rate;
		self->bounded = order->duration > 0;
		self->user_time = order->from;
		self->told_time = TRUE;
		self->playing = TRUE;
		self->paused = self->finished = FALSE;
		set_clock(self, order->from);
		tell_unlocked(self, WMT_STARTED, S_OK, 0, NULL);
		break;
	case DO_STOP:
		set_clock(self, 0);
		self->playing = self->paused = FALSE;
		tell_unlocked(self, WMT_STOPPED, S_OK, 0, NULL);
		break;
	case DO_PAUSE:
		set_clock(self, clock_now(self));
		self->paused = TRUE;
		break;
	case DO_RESUME:
		self->ticks = ticks_now();
		self->paused = FALSE;
		break;
	default:
		break;
	}
}

static void finish(reader *self, HRESULT status)
{
	QWORD until = self->film.until;
	self->finished = TRUE;
	if (FAILED(status)) {
		tell_unlocked(self, WMT_ERROR, status, 0, NULL);
		return;
	}
	if (self->bounded)
		tell_unlocked(self, WMT_END_OF_SEGMENT, S_OK, WMT_TYPE_QWORD, &until);
	else
		tell_unlocked(self, WMT_END_OF_STREAMING, S_OK, 0, NULL);
	tell_unlocked(self, WMT_EOF, S_OK, 0, NULL);
}

/* The timer that is due first, or none. */
static timer *next_timer(reader *self)
{
	timer *first = NULL;
	DWORD index;
	for (index = 0; index < MOST_TIMERS; ++index)
		if (self->timers[index].id && (!first || self->timers[index].when < first->when))
			first = &self->timers[index];
	return first;
}
static void ring(reader *self, timer *due)
{
	IWMReaderCallback *const callback = self->callback;
	void *const context = due->context;
	DWORD zero = 0;
	due->id = 0;
	IWMReaderCallback_AddRef(callback);
	LeaveCriticalSection(&self->lock);
	IWMReaderCallback_OnStatus(callback, WMT_TIMER, S_OK, WMT_TYPE_DWORD, (BYTE *)&zero, context);
	IWMReaderCallback_Release(callback);
	EnterCriticalSection(&self->lock);
}

/* Everything before the time the program's clock shows has been delivered. */
static void answer_time(reader *self)
{
	IWMReaderCallbackAdvanced *const more = self->more;
	void *const context = self->context;
	const QWORD time = self->user_time;
	self->told_time = TRUE;
	if (!more)
		return;
	IWMReaderCallbackAdvanced_AddRef(more);
	LeaveCriticalSection(&self->lock);
	IWMReaderCallbackAdvanced_OnTime(more, time, context);
	IWMReaderCallbackAdvanced_Release(more);
	EnterCriticalSection(&self->lock);
}

/* One step of playing; how long to wait before the next one, in milliseconds. */
static DWORD step(reader *self)
{
	timer *const due = next_timer(self);
	stream *from = NULL;
	sample item;
	HRESULT status;
	DWORD wait = INFINITE;
	if (!self->playing || self->paused)
		return INFINITE;
	if (due) {
		if (due->when <= clock_now(self)) {
			ring(self, due);
			return 0;
		}
		wait = wait_until(self, due->when);
	}
	if (!self->finished) {
		status = film_next(&self->film, 0, &self->commanded, &from);
		if (status == E_ABORT) {
			LeaveCriticalSection(&self->lock);
			Sleep(1);
			EnterCriticalSection(&self->lock);
			return 0;
		}
		if (FAILED(status)) {
			finish(self, status == NS_E_NO_MORE_SAMPLES ? S_OK : status);
			return 0;
		}
		if (from->next.time <= 0 || (QWORD)from->next.time <= clock_now(self)) {
			if (FAILED(status = film_take(&self->film, from, plain_buffer, NULL, &item)))
				finish(self, status);
			else
				deliver(self, &item);
			return 0;
		}
		wait = min(wait, wait_until(self, from->next.time));
	}
	if (self->user_clock && !self->told_time) {
		answer_time(self);
		return 0;
	}
	return wait;
}

static void free_reader(reader *self);

static DWORD WINAPI play(void *argument)
{
	reader *const self = argument;
	ULONG turn;
	BOOL orphan;
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	EnterCriticalSection(&self->lock);
	turn = self->turn;
	tell_unlocked(self, WMT_OPENED, S_OK, 0, NULL);
	while (turn == self->turn) {
		DWORD wait;
		if (self->command_count) {
			const command order = self->commands[0];
			memmove(self->commands, self->commands + 1, --self->command_count * sizeof *self->commands);
			if (!self->command_count)
				ResetEvent(self->commanded);
			obey(self, &order);
			continue;
		}
		wait = step(self);
		if (wait && turn == self->turn && !self->command_count)
			SleepConditionVariableCS(&self->changed, &self->lock, wait);
	}
	orphan = self->orphan;
	LeaveCriticalSection(&self->lock);
	if (orphan)
		free_reader(self);
	CoUninitialize();
	return 0;
}

static HRESULT order(reader *self, action what, QWORD from, LONGLONG duration, float rate, void *context)
{
	HRESULT status;
	SetEvent(self->commanded);
	if (FAILED(status = entered(self))) {
		ResetEvent(self->commanded);
		return status;
	}
	if (self->command_count == MOST_COMMANDS)
		return left(self, E_OUTOFMEMORY);
	self->commands[self->command_count++] = (command){what, from, duration, rate, context};
	SetEvent(self->commanded);
	WakeAllConditionVariable(&self->changed);
	return left(self, S_OK);
}

/* ---- opening and closing ---- */

static HRESULT open(reader *self, const WCHAR *name, IStream *from, IWMReaderCallback *callback, void *context)
{
	HRESULT status;
	if (!callback || (!name && !from))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (FAILED(status = open_film(&self->film, name, from)))
		return left(self, status);
	self->callback = callback;
	IWMReaderCallback_AddRef(callback);
	if (FAILED(IWMReaderCallback_QueryInterface(callback, &IID_IWMReaderCallbackAdvanced, (void **)&self->more)))
		self->more = NULL;
	self->context = context;
	self->name = name ? copy_text(name) : NULL;
	self->playing = self->paused = self->finished = FALSE;
	self->command_count = 0;
	memset(self->timers, 0, sizeof self->timers);
	ResetEvent(self->commanded);
	set_clock(self, 0);
	if (!(self->thread = CreateThread(NULL, 0, play, self, 0, &self->thread_id))) {
		IWMReaderCallback_Release(callback);
		self->callback = NULL;
		close_film(&self->film);
		return left(self, E_OUTOFMEMORY);
	}
	return left(self, S_OK);
}

/* The program may close the file from its callback, that is on the thread that has to end. */
static HRESULT close(reader *self)
{
	IWMReaderCallback *callback;
	IWMReaderCallbackAdvanced *more;
	HANDLE thread;
	HRESULT status;
	SetEvent(self->commanded);
	if (FAILED(status = entered(self)))
		return status;
	++self->turn;
	self->film.opened = FALSE;
	thread = self->thread;
	self->thread = NULL;
	WakeAllConditionVariable(&self->changed);
	LeaveCriticalSection(&self->lock);
	if (self->thread_id != GetCurrentThreadId())
		WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
	tell(self, WMT_CLOSED, S_OK, 0, NULL);
	EnterCriticalSection(&self->lock);
	close_film(&self->film);
	callback = self->callback;
	more = self->more;
	self->callback = NULL;
	self->more = NULL;
	LocalFree(self->name);
	self->name = NULL;
	self->playing = FALSE;
	LeaveCriticalSection(&self->lock);
	if (more)
		IWMReaderCallbackAdvanced_Release(more);
	IWMReaderCallback_Release(callback);
	return S_OK;
}

static void free_reader(reader *self)
{
	CloseHandle(self->commanded);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

/* ---- IWMReader ---- */

static HRESULT WINAPI reader_query(IWMReader *face, REFIID iid, void **out)
{
	reader *const self = (reader *)face;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IWMReader) ? (void *)face :
		same(iid, &IID_IWMReaderAdvanced) || same(iid, &IID_IWMReaderAdvanced2) || same(iid, &IID_IWMReaderAdvanced3) ||
		same(iid, &IID_IWMReaderAdvanced4) || same(iid, &IID_IWMReaderAdvanced5) || same(iid, &IID_IWMReaderAdvanced6) ? (void *)&self->advanced :
		same(iid, &IID_IWMReaderStreamClock) ? (void *)&self->clock :
		same(iid, &IID_IWMReaderTypeNegotiation) ? (void *)&self->negotiation : film_face(&self->film, iid);
	if (!*out)
		return E_NOINTERFACE;
	IWMReader_AddRef(face);
	return S_OK;
}
static ULONG WINAPI reader_reference(IWMReader *face) { return (ULONG)InterlockedIncrement(&((reader *)face)->references); }
static ULONG WINAPI reader_release(IWMReader *face)
{
	reader *const self = (reader *)face;
	const LONG count = InterlockedDecrement(&self->references);
	if (count)
		return (ULONG)count;
	/* What the program does with the reader in the calls that follow must not end it again. */
	self->references = 1;
	close(self);
	if (self->thread_id == GetCurrentThreadId())
		self->orphan = TRUE;
	else
		free_reader(self);
	return 0;
}
static HRESULT WINAPI reader_open(IWMReader *face, const WCHAR *name, IWMReaderCallback *callback, void *context)
{
	return open((reader *)face, name, NULL, callback, context);
}
static HRESULT WINAPI reader_close(IWMReader *face) { return close((reader *)face); }
static HRESULT count_outputs(const film *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = self->count;
	return S_OK;
}
static HRESULT WINAPI reader_outputs(IWMReader *face, DWORD *out) { WITH_FILM((reader *)face, count_outputs(&self->film, out)); }
static HRESULT WINAPI reader_output(IWMReader *face, DWORD number, IWMOutputMediaProps **out) { WITH_FILM((reader *)face, film_output(&self->film, number, out)); }
static HRESULT WINAPI reader_set_output(IWMReader *face, DWORD number, IWMOutputMediaProps *properties)
{
	WITH_FILM((reader *)face, film_set_output(&self->film, number, properties));
}
static HRESULT WINAPI reader_formats(IWMReader *face, DWORD number, DWORD *out) { WITH_FILM((reader *)face, film_output_formats(&self->film, number, out)); }
static HRESULT WINAPI reader_format(IWMReader *face, DWORD number, DWORD format, IWMOutputMediaProps **out)
{
	WITH_FILM((reader *)face, film_output_format(&self->film, number, format, out));
}
static HRESULT WINAPI reader_start(IWMReader *face, QWORD from, QWORD duration, float rate, void *context)
{
	/* The time that stands for "go on from here" after a change of streams or outputs. */
	const QWORD go_on = ~(QWORD)0;
	reader *const self = (reader *)face;
	if (from == go_on) {
		EnterCriticalSection(&self->lock);
		from = clock_now(self);
		LeaveCriticalSection(&self->lock);
	}
	return order(self, DO_START, from, (LONGLONG)duration, rate > 0 ? rate : 1, context);
}
static HRESULT WINAPI reader_stop(IWMReader *face) { return order((reader *)face, DO_STOP, 0, 0, 0, NULL); }
static HRESULT WINAPI reader_pause(IWMReader *face) { return order((reader *)face, DO_PAUSE, 0, 0, 0, NULL); }
static HRESULT WINAPI reader_resume(IWMReader *face) { return order((reader *)face, DO_RESUME, 0, 0, 0, NULL); }
static const IWMReaderVtbl reader_table = {reader_query, reader_reference, reader_release, reader_open, reader_close, reader_outputs, reader_output,
	reader_set_output, reader_formats, reader_format, reader_start, reader_stop, reader_pause, reader_resume};

/* ---- IWMReaderAdvanced ---- */

typedef IWMReaderAdvanced6 advanced;

static HRESULT WINAPI more_query(advanced *face, REFIID iid, void **out) { return reader_query(&of_advanced(face)->face, iid, out); }
static ULONG WINAPI more_reference(advanced *face) { return reader_reference(&of_advanced(face)->face); }
static ULONG WINAPI more_release(advanced *face) { return reader_release(&of_advanced(face)->face); }

/* A switch that the program sets and asks for. */
static HRESULT set_flag(BOOL *place, BOOL value)
{
	*place = !!value;
	return S_OK;
}
static HRESULT give_flag(const BOOL *place, WINBOOL *out)
{
	if (!place || !out)
		return E_INVALIDARG;
	*out = *place;
	return S_OK;
}
static HRESULT choose_clock(reader *self, BOOL own)
{
	if (own && !self->more)
		return NS_E_INVALID_REQUEST;
	set_clock(self, clock_now(self));
	self->user_time = self->base;
	self->user_clock = !!own;
	WakeAllConditionVariable(&self->changed);
	return S_OK;
}
static HRESULT WINAPI more_set_clock(advanced *face, WINBOOL own) { WITH_FILM(of_advanced(face), choose_clock(self, own)); }
static HRESULT WINAPI more_clock(advanced *face, WINBOOL *out) { WITH_FILM(of_advanced(face), give_flag(&self->user_clock, out)); }
static HRESULT new_time(reader *self, QWORD time)
{
	if (!self->user_clock)
		return E_UNEXPECTED;
	self->user_time = time;
	self->told_time = FALSE;
	WakeAllConditionVariable(&self->changed);
	return S_OK;
}
static HRESULT WINAPI more_time(advanced *face, QWORD time) { WITH_FILM(of_advanced(face), new_time(self, time)); }
static HRESULT WINAPI more_set_manual(advanced *face, WINBOOL manual) { WITH_FILM(of_advanced(face), set_flag(&self->manual, manual)); }
static HRESULT WINAPI more_manual(advanced *face, WINBOOL *out) { WITH_FILM(of_advanced(face), give_flag(&self->manual, out)); }

static HRESULT select_streams(reader *self, WORD count, const WORD *numbers, const WMT_STREAM_SELECTION *selections)
{
	return self->manual ? film_select(&self->film, count, numbers, selections) : NS_E_INVALID_REQUEST;
}
static HRESULT WINAPI more_select(advanced *face, WORD count, WORD *numbers, WMT_STREAM_SELECTION *selections)
{
	WITH_FILM(of_advanced(face), select_streams(self, count, numbers, selections));
}
static HRESULT WINAPI more_selected(advanced *face, WORD number, WMT_STREAM_SELECTION *out)
{
	WITH_FILM(of_advanced(face), film_selected(&self->film, number, out));
}
static HRESULT WINAPI more_set_calls(advanced *face, WINBOOL wanted) { WITH_FILM(of_advanced(face), set_flag(&self->selection_calls, wanted)); }
static HRESULT WINAPI more_calls(advanced *face, WINBOOL *out) { WITH_FILM(of_advanced(face), give_flag(&self->selection_calls, out)); }

static HRESULT set_stored(reader *self, WORD number, BOOL stored)
{
	stream *const item = stream_numbered(&self->film, number);
	if (!item || (stored && !self->more))
		return NS_E_INVALID_REQUEST;
	if (item->compressed != !!stored)
		self->film.running = FALSE;
	item->compressed = !!stored;
	return S_OK;
}
static HRESULT WINAPI more_set_stored(advanced *face, WORD number, WINBOOL stored) { WITH_FILM(of_advanced(face), set_stored(self, number, stored)); }
static HRESULT stored_flag(reader *self, WORD number, WINBOOL *out)
{
	const stream *const item = stream_numbered(&self->film, number);
	return give_flag(item ? &item->compressed : NULL, out);
}
static HRESULT WINAPI more_stored(advanced *face, WORD number, WINBOOL *out) { WITH_FILM(of_advanced(face), stored_flag(self, number, out)); }

static HRESULT set_own(reader *self, stream *item, BOOL stored, BOOL own)
{
	if (!item)
		return E_INVALIDARG;
	if (own && !self->more)
		return NS_E_INVALID_REQUEST;
	return set_flag(&item->own_buffers[stored], own);
}
static HRESULT WINAPI more_set_own(advanced *face, DWORD number, WINBOOL own)
{
	WITH_FILM(of_advanced(face), set_own(self, output_numbered(&self->film, number), FALSE, own));
}
static HRESULT WINAPI more_set_own_stored(advanced *face, WORD number, WINBOOL own)
{
	WITH_FILM(of_advanced(face), set_own(self, stream_numbered(&self->film, number), TRUE, own));
}
static HRESULT own_flag(const stream *item, BOOL stored, WINBOOL *out) { return give_flag(item ? &item->own_buffers[stored] : NULL, out); }
static HRESULT WINAPI more_own(advanced *face, DWORD number, WINBOOL *out)
{
	WITH_FILM(of_advanced(face), own_flag(output_numbered(&self->film, number), FALSE, out));
}
static HRESULT WINAPI more_own_stored(advanced *face, WORD number, WINBOOL *out)
{
	WITH_FILM(of_advanced(face), own_flag(stream_numbered(&self->film, number), TRUE, out));
}

static HRESULT WINAPI more_statistics(advanced *face, WM_READER_STATISTICS *out)
{
	if (!out || out->cbSize != sizeof *out)
		return E_INVALIDARG;
	memset(out, 0, sizeof *out);
	out->cbSize = sizeof *out;
	out->wQuality = 100;
	return S_OK;
}
static HRESULT WINAPI more_client(advanced *face, WM_READER_CLIENTINFO *about) { return about ? S_OK : E_INVALIDARG; }

static HRESULT most(const stream *item, BOOL stored, DWORD *out)
{
	if (!item || !out)
		return E_INVALIDARG;
	*out = stored && item->about.video ? item->about.width * item->about.height * 3 / 2 : largest_sample(item->output);
	return S_OK;
}
static HRESULT WINAPI more_most(advanced *face, DWORD number, DWORD *out) { WITH_FILM(of_advanced(face), most(output_numbered(&self->film, number), FALSE, out)); }
static HRESULT WINAPI more_most_stored(advanced *face, WORD number, DWORD *out)
{
	WITH_FILM(of_advanced(face), most(stream_numbered(&self->film, number), TRUE, out));
}
static HRESULT WINAPI more_late(advanced *face, QWORD lateness) { WITH_FILM(of_advanced(face), S_OK); }

static HRESULT WINAPI more_set_mode(advanced *face, WMT_PLAY_MODE mode)
{
	of_advanced(face)->mode = mode;
	return S_OK;
}
static HRESULT WINAPI more_mode(advanced *face, WMT_PLAY_MODE *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = of_advanced(face)->mode;
	return S_OK;
}
/* The whole file is there from the start. */
static HRESULT WINAPI more_buffered(advanced *face, DWORD *percent, QWORD *time)
{
	if (percent)
		*percent = 100;
	if (time)
		*time = 0;
	return S_OK;
}
static HRESULT WINAPI more_downloaded(advanced *face, DWORD *percent, QWORD *bytes, QWORD *time)
{
	if (bytes)
		*bytes = of_advanced(face)->film.source.size;
	return more_buffered(face, percent, time);
}
static HRESULT WINAPI more_saved(advanced *face, DWORD *percent) { return more_buffered(face, percent, NULL); }

static HRESULT save(const source *from, const WCHAR *name)
{
	enum { PART = 1 << 16 };
	BYTE *const part = LocalAlloc(LMEM_FIXED, PART);
	HANDLE file;
	UINT64 done = 0;
	HRESULT status = S_OK;
	if (!name || !part) {
		LocalFree(part);
		return name ? E_OUTOFMEMORY : E_INVALIDARG;
	}
	file = CreateFileW(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		status = HRESULT_FROM_WIN32(GetLastError());
	while (SUCCEEDED(status) && done < from->size) {
		const DWORD size = read_source(from, done, part, PART);
		DWORD wrote;
		if (!size)
			status = E_FAIL;
		else if (!WriteFile(file, part, size, &wrote, NULL))
			status = HRESULT_FROM_WIN32(GetLastError());
		done += size;
	}
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	LocalFree(part);
	return status;
}
static HRESULT WINAPI more_save(advanced *face, const WCHAR *name) { WITH_FILM(of_advanced(face), save(&self->film.source, name)); }
static HRESULT WINAPI more_can_save(advanced *face, WINBOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = TRUE;
	return S_OK;
}
static HRESULT WINAPI more_cancel(advanced *face) { return S_OK; }

static HRESULT WINAPI more_protocol(advanced *face, WCHAR *to, DWORD *room)
{
	WITH_FILM(of_advanced(face), give_text(self->film.source.stream && self->name ? L"http" : L"file", to, room));
}
static HRESULT WINAPI more_address(advanced *face, WCHAR *to, DWORD *room) { WITH_FILM(of_advanced(face), give_text(self->name ? self->name : L"", to, room)); }

static HRESULT WINAPI more_start_marker(advanced *face, WORD index, QWORD duration, float rate, void *context)
{
	reader *const self = of_advanced(face);
	const HRESULT status = entered(self);
	QWORD time = 0;
	BOOL found;
	if (FAILED(status))
		return status;
	if ((found = index < self->film.header.marker_count))
		time = self->film.header.markers[index].time;
	LeaveCriticalSection(&self->lock);
	return found ? reader_start(&self->face, time, duration, rate, context) : E_INVALIDARG;
}
static HRESULT WINAPI more_start_place(advanced *face, WORD number, void *from, void *duration, WMT_OFFSET_FORMAT format, float rate, void *context)
{
	if (!from)
		return E_INVALIDARG;
	if (format != WMT_OFFSET_FORMAT_100NS && format != WMT_OFFSET_FORMAT_100NS_APPROXIMATE)
		return NS_E_INVALID_REQUEST;
	return reader_start(&of_advanced(face)->face, *(const QWORD *)from, duration ? *(const QWORD *)duration : 0, rate, context);
}

static HRESULT WINAPI more_setting(advanced *face, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE *type, BYTE *value, WORD *length)
{
	WITH_FILM(of_advanced(face), film_setting(&self->film, number, name, type, value, length));
}
static HRESULT WINAPI more_set_setting(advanced *face, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE type, const BYTE *value, WORD length)
{
	WITH_FILM(of_advanced(face), film_set_setting(&self->film, number, name, type, value, length));
}
static HRESULT WINAPI more_preroll(advanced *face, QWORD from, QWORD duration, float rate) { WITH_FILM(of_advanced(face), S_OK); }
static HRESULT WINAPI more_set_log(advanced *face, WINBOOL wanted) { return set_flag(&of_advanced(face)->log_id, wanted); }
static HRESULT WINAPI more_log(advanced *face, WINBOOL *out) { return give_flag(&of_advanced(face)->log_id, out); }
static HRESULT WINAPI more_nothing(advanced *face) { return S_OK; }
static HRESULT WINAPI more_open(advanced *face, IStream *from, IWMReaderCallback *callback, void *context)
{
	return open(of_advanced(face), NULL, from, callback, context);
}

static HRESULT WINAPI more_languages(advanced *face, DWORD number, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 1;
	return S_OK;
}
static HRESULT WINAPI more_language(advanced *face, DWORD number, WORD index, WCHAR *to, WORD *room)
{
	return IWMLanguageList_GetLanguageDetails(&of_advanced(face)->film.language_face, index, to, room);
}
static HRESULT WINAPI more_speed(advanced *face, double *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 1;
	return S_OK;
}
static HRESULT WINAPI more_fast(advanced *face, WINBOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = FALSE;
	return S_OK;
}
static HRESULT WINAPI more_log_word(advanced *face, const WCHAR *space, const WCHAR *name, const WCHAR *value) { return S_OK; }
static HRESULT WINAPI more_hook(advanced *face, DWORD number, IWMPlayerHook *hook) { return S_OK; }
static HRESULT WINAPI more_protect(advanced *face, BYTE *certificate, DWORD size, DWORD type, DWORD flags, BYTE *vector, DWORD *vector_size) { return E_NOTIMPL; }

static const IWMReaderAdvanced6Vtbl advanced_table = {more_query, more_reference, more_release, more_set_clock, more_clock, more_time, more_set_manual,
	more_manual, more_select, more_selected, more_set_calls, more_calls, more_set_stored, more_stored, more_set_own, more_own, more_set_own_stored,
	more_own_stored, more_statistics, more_client, more_most, more_most_stored, more_late, more_set_mode, more_mode, more_buffered, more_downloaded,
	more_saved, more_save, more_protocol, more_start_marker, more_setting, more_set_setting, more_preroll, more_set_log, more_log, more_nothing, more_open,
	more_nothing, more_start_place, more_languages, more_language, more_speed, more_fast, more_log_word, more_nothing, more_can_save, more_cancel,
	more_address, more_hook, more_protect};

/* ---- the clock and the trial of a type ---- */

static HRESULT WINAPI clock_query(IWMReaderStreamClock *face, REFIID iid, void **out) { return reader_query(&of_clock(face)->face, iid, out); }
static ULONG WINAPI clock_reference(IWMReaderStreamClock *face) { return reader_reference(&of_clock(face)->face); }
static ULONG WINAPI clock_release(IWMReaderStreamClock *face) { return reader_release(&of_clock(face)->face); }
static HRESULT give_time(const reader *self, QWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = clock_now(self);
	return S_OK;
}
static HRESULT WINAPI clock_time(IWMReaderStreamClock *face, QWORD *out) { WITH_FILM(of_clock(face), give_time(self, out)); }
static HRESULT add_timer(reader *self, QWORD when, void *context, DWORD *id)
{
	DWORD index;
	if (!id)
		return E_INVALIDARG;
	for (index = 0; index < MOST_TIMERS; ++index)
		if (!self->timers[index].id) {
			self->timers[index] = (timer){*id = ++self->last_timer, when, context};
			WakeAllConditionVariable(&self->changed);
			return S_OK;
		}
	return E_OUTOFMEMORY;
}
static HRESULT WINAPI clock_set_timer(IWMReaderStreamClock *face, QWORD when, void *context, DWORD *id)
{
	WITH_FILM(of_clock(face), add_timer(self, when, context, id));
}
static HRESULT drop_timer(reader *self, DWORD id)
{
	DWORD index;
	for (index = 0; index < MOST_TIMERS; ++index)
		if (id && self->timers[index].id == id) {
			self->timers[index].id = 0;
			return S_OK;
		}
	return E_INVALIDARG;
}
static HRESULT WINAPI clock_kill_timer(IWMReaderStreamClock *face, DWORD id) { WITH_FILM(of_clock(face), drop_timer(self, id)); }
static const IWMReaderStreamClockVtbl clock_table = {clock_query, clock_reference, clock_release, clock_time, clock_set_timer, clock_kill_timer};

static HRESULT WINAPI negotiation_query(IWMReaderTypeNegotiation *face, REFIID iid, void **out) { return reader_query(&of_negotiation(face)->face, iid, out); }
static ULONG WINAPI negotiation_reference(IWMReaderTypeNegotiation *face) { return reader_reference(&of_negotiation(face)->face); }
static ULONG WINAPI negotiation_release(IWMReaderTypeNegotiation *face) { return reader_release(&of_negotiation(face)->face); }
static HRESULT WINAPI negotiation_try(IWMReaderTypeNegotiation *face, DWORD number, IWMOutputMediaProps *properties)
{
	WITH_FILM(of_negotiation(face), film_accepts(&self->film, number, properties));
}
static const IWMReaderTypeNegotiationVtbl negotiation_table = {negotiation_query, negotiation_reference, negotiation_release, negotiation_try};

HRESULT make_reader(IWMReader **out)
{
	reader *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self || !(self->commanded = CreateEventW(NULL, TRUE, FALSE, NULL))) {
		LocalFree(self);
		return E_OUTOFMEMORY;
	}
	self->face.lpVtbl = (IWMReaderVtbl *)&reader_table;
	self->advanced.lpVtbl = (IWMReaderAdvanced6Vtbl *)&advanced_table;
	self->clock.lpVtbl = (IWMReaderStreamClockVtbl *)&clock_table;
	self->negotiation.lpVtbl = (IWMReaderTypeNegotiationVtbl *)&negotiation_table;
	self->references = 1;
	self->rate = 1;
	InitializeCriticalSection(&self->lock);
	InitializeConditionVariable(&self->changed);
	begin_film(&self->film, (IUnknown *)&self->face);
	*out = &self->face;
	return S_OK;
}
