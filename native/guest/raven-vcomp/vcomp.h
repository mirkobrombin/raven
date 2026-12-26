/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The OpenMP runtime programs compiled with Visual C++ call: teams of threads, and the sharing of loops among them. */
#pragma once

#include <windows.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size)
#define FREE(block) HeapFree(GetProcessHeap(), 0, block)
/* The work constructs without a barrier between them that threads of one team may be in at once. */
#define SLOTS 8

/* What the threads of a team share of one loop, group of sections or single block. */
typedef struct {
	volatile LONG number;       /* which construct of the region it serves */
	volatile LONG staying;      /* the threads that have yet to leave it */
	volatile LONG freed;        /* how often the last one left, which tells apart two constructs with as many threads in them */
	volatile LONG ordered;      /* the iteration whose ordered block may run */
	volatile LONGLONG taken;
} slot;

typedef struct {
	int count;
	BOOL inside;                /* of a region that more than one thread runs */
	void *function;
	void **arguments;
	int argument_count;
	void (*body)(void *);       /* runs instead of the function when the arguments differ between threads */
	void *context;
	volatile LONG arrived, phase, running;
	volatile LONG signed_in;    /* at the barriers only the master waits at */
	void **shared;              /* the values a single block hands to the other threads */
	slot slots[SLOTS];
} team;

enum schedule {
	SCHEDULE_STATIC = 1,
	SCHEDULE_DYNAMIC = 2,
	SCHEDULE_GUIDED = 3,
	SCHEDULE_RUNTIME = 4,
	SCHEDULE_SPLIT              /* one even part for every thread */
};

/* Where a thread is in the region it runs. */
typedef struct {
	team *of;
	int number;
	LONG constructs;            /* passed so far */
	LONG master_barriers;
	UINT received;              /* of the shared values */
	slot *in;
	enum schedule schedule;
	ULONGLONG first, last, step, count, chunk, position;
	LONG ordinal;               /* the iteration ordered blocks are at */
	BOOL ordered_done;
} place;

place *here(void);
void raven_barrier(place *at);
/* Runs a function in a team of `count` threads; 0 leaves the count to what the program set. */
void run_team(team *what, int count, BOOL parallel);
void raven_call(void *function, int count, void **arguments);

/* Until the value is another one. */
void wait_while(volatile LONG *value, LONG old);
void raise_value(volatile LONG *value);

slot *enter_construct(place *at);
void leave_construct(place *at);
void default_schedule(enum schedule *kind, ULONGLONG *chunk);
