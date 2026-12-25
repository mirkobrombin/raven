/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Teams: the threads that run a parallel region together, and how they wait for each other. A thread that starts regions keeps its helpers,
 * so that a thread of a number is the same one from region to region, as variables of a thread need. */
#include "vcomp.h"

typedef struct {
	volatile LONG turn;
	BOOL quit;
	int number;
	team *of;
} worker;

typedef struct {
	place *at;
	int wanted;                 /* for the next region alone */
	worker **workers;
	int worker_count, busy;     /* the first ones run the regions around the one that begins */
} thread;

static DWORD tls = TLS_OUT_OF_INDEXES;
static LONG processors, most, nested, dynamic;
static enum schedule set_schedule = SCHEDULE_SPLIT;
static ULONGLONG set_chunk;

static team alone = {1};

static thread *current(void)
{
	thread *self = TlsGetValue(tls);
	if (!self && (self = ALLOC(sizeof *self)))
		TlsSetValue(tls, self);
	return self;
}

place *here(void)
{
	thread *const self = current();
	if (!self->at) {
		place *const outside = ALLOC(sizeof *outside + sizeof(team));
		outside->of = (team *)(outside + 1);
		*outside->of = alone;
		for (int index = 0; index < SLOTS; ++index)
			outside->of->slots[index].number = -1;
		self->at = outside;
	}
	return self->at;
}

void wait_while(volatile LONG *value, LONG old)
{
	for (int turn = 0; processors > 1 && turn < 2000; ++turn) {
		if (*value != old)
			return;
		YieldProcessor();
	}
	while (*value == old)
		WaitOnAddress(value, &old, sizeof old, INFINITE);
}

void raise_value(volatile LONG *value)
{
	InterlockedIncrement(value);
	WakeByAddressAll((void *)value);
}

void raven_barrier(place *at)
{
	team *const of = at->of;
	const LONG phase = of->phase;
	if (at->in)
		leave_construct(at);
	if (InterlockedIncrement(&of->arrived) < of->count) {
		wait_while(&of->phase, phase);
		return;
	}
	of->arrived = 0;
	raise_value(&of->phase);
}

static void run_part(team *of, int number)
{
	thread *const self = current();
	place *const before = self->at;
	place now = {of, number};
	self->at = &now;
	self->wanted = 0;
	if (of->body)
		of->body(of->context);
	else
		raven_call(of->function, of->argument_count, of->arguments);
	if (now.in)
		leave_construct(&now);
	self->at = before;
}

static DWORD WINAPI work(void *context)
{
	worker *const self = context;
	for (LONG turn = 0;; ++turn) {
		wait_while(&self->turn, turn);
		if (self->quit)
			break;
		team *const of = self->of;
		run_part(of, self->number);
		/* The team is gone as soon as its master sees that nobody runs. */
		volatile LONG *const running = &of->running;
		if (!InterlockedDecrement(running))
			WakeByAddressAll((void *)running);
	}
	FREE(self);
	return 0;
}

/* The helpers there are, up to this many. */
static int gather(thread *self, int wanted)
{
	static LONG held;
	HMODULE own;
	if (wanted <= self->worker_count)
		return wanted;
	worker **const more = ALLOC(wanted * sizeof *more);
	if (!more)
		return self->worker_count;
	/* Helpers wait in this library's code for as long as the program runs. */
	if (!InterlockedExchange(&held, 1))
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)work, &own);
	for (int index = 0; index < self->worker_count; ++index)
		more[index] = self->workers[index];
	FREE(self->workers);
	self->workers = more;
	while (self->worker_count < wanted) {
		worker *const made = ALLOC(sizeof *made);
		const HANDLE started = made ? CreateThread(NULL, 0, work, made, 0, NULL) : NULL;
		if (!started) {
			FREE(made);
			break;
		}
		CloseHandle(started);
		more[self->worker_count++] = made;
	}
	return self->worker_count;
}

void run_team(team *what, int count, BOOL parallel)
{
	thread *const self = current();
	const BOOL inside = here()->of->inside;
	if (!count)
		count = self->wanted ? self->wanted : most;
	if (!parallel || (inside && !nested))
		count = 1;
	const int busy = self->busy, helpers = count > 1 ? gather(self, busy + count - 1) - busy : 0;
	worker **const own = self->workers + busy;
	what->count = helpers + 1;
	what->inside = inside || helpers;
	what->running = helpers;
	for (int index = 0; index < SLOTS; ++index)
		what->slots[index].number = -1;
	for (int index = 0; index < helpers; ++index) {
		own[index]->of = what;
		own[index]->number = index + 1;
		raise_value(&own[index]->turn);
	}
	self->busy = busy + helpers;
	run_part(what, 0);
	self->busy = busy;
	for (LONG left; (left = what->running);)
		wait_while(&what->running, left);
}

void __cdecl _vcomp_fork(BOOL parallel, int count, void *function, ...)
{
	va_list arguments;
	team own = {0};
	va_start(arguments, function);
	own.function = function;
	own.argument_count = count;
	own.arguments = (void **)arguments;
	run_team(&own, 0, parallel);
	va_end(arguments);
}

/* ---- waiting ---- */

void __cdecl _vcomp_barrier(void)
{
	place *const at = here();
	at->received = 0;
	raven_barrier(at);
}
