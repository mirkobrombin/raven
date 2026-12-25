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
