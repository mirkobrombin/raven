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
