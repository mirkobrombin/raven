/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The sharing of work: loops in all their schedules, sections, single blocks, and loops made parallel by the compiler itself. */
#include "vcomp.h"

#define UP 0x40                 /* the loop counts upwards */

/* ---- constructs ---- */

slot *enter_construct(place *at)
{
	if (at->in)
		leave_construct(at);
	const LONG number = at->constructs++;
	slot *const own = &at->of->slots[number % SLOTS];
	for (;;) {
		const LONG freed = own->freed, serving = own->number;
		if (serving == number)
			break;
		/* The first to come takes the slot over once the last left the construct it served. */
		const LONG staying = own->staying;
		/* Who stays counts for the construct the slot serves, so both must have been read of the same one. */
		if (own->number != serving)
			continue;
		if (serving != -2 && staying) {
			wait_while(&own->freed, freed);
		} else if (serving != -2 && InterlockedCompareExchange(&own->number, -2, serving) == serving) {
			own->taken = 0;
			own->ordered = 0;
			own->staying = at->of->count;
			InterlockedExchange(&own->number, number);
			WakeByAddressAll((void *)&own->number);
		} else {
			wait_while(&own->number, -2);
		}
	}
	return at->in = own;
}

void leave_construct(place *at)
{
	slot *const own = at->in;
	at->in = NULL;
	if (!InterlockedDecrement(&own->staying))
		raise_value(&own->freed);
}

/* ---- loops whose parts are known from the start ---- */

/* The part of `count` iterations that is a thread's: where it begins, and how many they are. */
static ULONGLONG even_part(const place *at, ULONGLONG count, ULONGLONG *begin)
{
	const ULONGLONG threads = at->of->count, whole = count / threads, rest = count % threads, number = at->number;
	*begin = number * whole + (number < rest ? number : rest);
	return whole + (number < rest);
}

#define STATIC_LOOPS(suffix, whole_type, wide) \
	void __cdecl _vcomp_for_static_simple_init##suffix(wide first, wide last, whole_type step, BOOL up, wide *begin, wide *end) \
	{ \
		const place *const at = here(); \
		ULONGLONG from; \
		if (at->of->count == 1) { \
			*begin = first; \
			*end = last; \
			return; \
		} \
		if (step <= 0) { \
			*begin = 0; \
			*end = up ? -1 : 1; \
			return; \
		} \
		const wide count = (up ? last - first : first - last) / (wide)step + 1, way = up ? step : -step; \
		const wide own = (wide)even_part(at, count, &from); \
		*begin = own ? first + (wide)from * way : first; \
		*end = *begin + (own - 1) * way; \
	} \
	/* The parts are given by the first and the way to the next; the loop itself ends the last one, whose beginning it is told. */ \
	void __cdecl _vcomp_for_static_init##suffix(whole_type first, whole_type last, whole_type step, whole_type chunk, wide *loops, whole_type *begin, whole_type *end, \
		whole_type *next, whole_type *last_chunk) \
	{ \
		const place *const at = here(); \
		const wide threads = at->of->count, own = at->number; \
		if (threads == 1 && chunk != 1) { \
			*loops = 1; \
			*begin = first; \
			*end = last; \
			*next = 0; \
			*last_chunk = first; \
			return; \
		} \
		if (step <= 0) { \
			*loops = 0; \
			return; \
		} \
		if (first == last) { \
			*loops = !own; \
			if (!own) \
				*begin = *end = *last_chunk = first; \
			return; \
		} \
		const wide size = chunk > 0 ? chunk : 1; \
		const wide count = (first < last ? (wide)last - (wide)first : (wide)first - (wide)last) / (wide)step + 1; \
		const wide chunks = count / size + !!(count % size), way = first < last ? (wide)step : -(wide)step; \
		*loops = chunks / threads + (own < chunks % threads); \
		*begin = (whole_type)((wide)first + own * size * way); \
		*end = (whole_type)((wide)*begin + (size - 1) * way); \
		*next = (whole_type)(threads * size * way); \
		*last_chunk = (whole_type)((wide)first + (chunks - 1) * size * way); \
	}

STATIC_LOOPS(, int, UINT)
STATIC_LOOPS(_i8, LONGLONG, ULONGLONG)

void __cdecl _vcomp_for_static_end(void) {}

/* ---- loops whose threads come for more ---- */

static void begin_loop(UINT flags, ULONGLONG first, ULONGLONG last, ULONGLONG step, ULONGLONG count, ULONGLONG chunk)
{
	place *const at = here();
	enter_construct(at);
	at->schedule = flags & 7;
	at->chunk = chunk;
	if (at->schedule == SCHEDULE_RUNTIME)
		default_schedule(&at->schedule, &at->chunk);
	if (at->schedule == SCHEDULE_STATIC && !at->chunk)
		at->schedule = SCHEDULE_SPLIT;
	if (!at->chunk)
		at->chunk = 1;
	at->first = first;
	at->last = last;
	at->step = flags & UP ? step : -step;
	at->count = count;
	at->position = at->schedule == SCHEDULE_STATIC ? at->number * at->chunk : 0;
	at->ordered_done = FALSE;
}
