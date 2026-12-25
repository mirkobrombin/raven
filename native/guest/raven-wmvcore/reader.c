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
