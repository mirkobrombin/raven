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
