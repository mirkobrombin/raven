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

/* The next part: where it begins among the iterations, and how many they are, none at the end. */
static ULONGLONG next_part(place *at, ULONGLONG *begin)
{
	const ULONGLONG threads = at->of->count;
	slot *const own = at->in;
	ULONGLONG size = 0;
	*begin = at->count;
	switch (at->schedule) {
	case SCHEDULE_DYNAMIC:
		*begin = InterlockedExchangeAdd64(&own->taken, at->chunk);
		size = at->chunk;
		break;
	case SCHEDULE_GUIDED:
		for (LONGLONG seen = own->taken;;) {
			const ULONGLONG left = at->count - seen;
			size = left / threads + !!(left % threads);
			if (size < at->chunk)
				size = at->chunk;
			if (size > left)
				size = left;
			*begin = seen;
			const LONGLONG found = InterlockedCompareExchange64(&own->taken, seen + size, seen);
			if (found == seen)
				break;
			seen = found;
		}
		break;
	case SCHEDULE_STATIC:
		*begin = at->position;
		at->position += threads * at->chunk;
		size = at->chunk;
		break;
	case SCHEDULE_SPLIT:
		if (!at->position)
			size = even_part(at, at->count, begin);
		at->position = 1;
		break;
	default:
		break;
	}
	if (*begin >= at->count)
		return 0;
	return size < at->count - *begin ? size : at->count - *begin;
}

static BOOL next_loop(ULONGLONG *begin, ULONGLONG *end)
{
	place *const at = here();
	ULONGLONG from, size = 0;
	if (!at->in)
		return FALSE;
	if (at->of->count == 1 && at->schedule != SCHEDULE_DYNAMIC) {
		from = 0;
		size = at->position ? 0 : at->count;
		at->position = 1;
	} else {
		size = next_part(at, &from);
	}
	if (!size) {
		leave_construct(at);
		return FALSE;
	}
	at->ordinal = (LONG)from;
	*begin = at->first + from * at->step;
	*end = at->of->count == 1 && size == at->count ? at->last : *begin + (size - 1) * at->step;
	return TRUE;
}

#define DYNAMIC_LOOPS(suffix, whole_type, wide) \
	void __cdecl _vcomp_for_dynamic_init##suffix(UINT flags, wide first, wide last, whole_type step, wide chunk) \
	{ \
		const ULONGLONG count = step ? (ULONGLONG)((flags & UP ? last - first : first - last) / (wide)step) + 1 : 0; \
		begin_loop(flags, first, last, (ULONGLONG)step, count, chunk); \
	} \
	BOOL __cdecl _vcomp_for_dynamic_next##suffix(wide *begin, wide *end) \
	{ \
		ULONGLONG from, to; \
		if (!next_loop(&from, &to)) \
			return FALSE; \
		*begin = (wide)from; \
		*end = (wide)to; \
		return TRUE; \
	}

DYNAMIC_LOOPS(, int, UINT)
DYNAMIC_LOOPS(_i8, LONGLONG, ULONGLONG)

/* ---- blocks in the order of the iterations ---- */

static void pass_turn(place *at)
{
	at->ordered_done = TRUE;
	raise_value(&at->in->ordered);
}

void __cdecl _vcomp_ordered_begin(void)
{
	place *const at = here();
	if (!at->in)
		return;
	for (LONG seen; (seen = at->in->ordered) != at->ordinal;)
		wait_while(&at->in->ordered, seen);
}

void __cdecl _vcomp_ordered_end(void)
{
	place *const at = here();
	if (at->in)
		pass_turn(at);
}

/* Every iteration ends with this, also one that did not come to its ordered block. */
void __cdecl _vcomp_ordered_loop_end(void)
{
	place *const at = here();
	if (!at->in)
		return;
	if (!at->ordered_done) {
		_vcomp_ordered_begin();
		pass_turn(at);
	}
	at->ordered_done = FALSE;
	++at->ordinal;
}

/* ---- sections and single blocks ---- */

void __cdecl _vcomp_sections_init(int count)
{
	place *const at = here();
	enter_construct(at);
	at->count = count > 0 ? count : 0;
}

int __cdecl _vcomp_sections_next(void)
{
	place *const at = here();
	if (!at->in)
		return -1;
	const ULONGLONG own = InterlockedExchangeAdd64(&at->in->taken, 1);
	if (own < at->count)
		return (int)own;
	leave_construct(at);
	return -1;
}

BOOL __cdecl _vcomp_single_begin(int flags)
{
	place *const at = here();
	const BOOL first = !InterlockedExchange64(&enter_construct(at)->taken, 1);
	leave_construct(at);
	return first;
}

void __cdecl _vcomp_single_end(void) {}

/* ---- loops the compiler made parallel ---- */

typedef struct {
	void *function;
	int first, last, step;
	BOOL inclusive, shared;     /* whether the last iteration is the loop's end itself, and whether threads come for more */
	int argument_count;         /* with the two of the range */
	void **arguments;
	ULONGLONG count;
} vector_loop;

static void run_range(const vector_loop *loop, int begin, int end)
{
	void *own[2 + loop->argument_count];
	own[0] = (void *)(LONG_PTR)begin;
	own[1] = (void *)(LONG_PTR)end;
	for (int index = 2; index < loop->argument_count; ++index)
		own[index] = loop->arguments[index - 2];
	raven_call(loop->function, loop->argument_count, own);
}

static void run_vector(void *context)
{
	const vector_loop *const loop = context;
	const int past = loop->inclusive ? 0 : loop->step < 0 ? -1 : 1;
	place *const at = here();
	ULONGLONG begin, size;
	if (at->of->count == 1) {
		run_range(loop, loop->first, loop->last);
		return;
	}
	if (!loop->shared) {
		size = even_part(at, loop->count, &begin);
		const int from = loop->first + (int)begin * loop->step;
		if (size)
			run_range(loop, from, from + (int)(size - 1) * loop->step + past);
		return;
	}
	enter_construct(at);
	at->schedule = SCHEDULE_GUIDED;
	at->count = loop->count;
	at->chunk = 1;
	while ((size = next_part(at, &begin))) {
		const int from = loop->first + (int)begin * loop->step;
		run_range(loop, from, from + (int)(size - 1) * loop->step + past);
	}
	leave_construct(at);
}

void __cdecl C2VectParallel(int first, int last, int step, BOOL inclusive, int threads, int shared, void *function, int count, ...)
{
	va_list arguments;
	va_start(arguments, count);
	vector_loop loop = {function, first, last, step, inclusive, shared, count, (void **)arguments};
	const LONGLONG distance = ((LONGLONG)last - first) * (step < 0 ? -1 : 1) + !!inclusive, stride = step < 0 ? -(LONGLONG)step : step;
	loop.count = distance > 0 && stride ? (distance + stride - 1) / stride : 0;
	team own = {0};
	own.body = run_vector;
	own.context = &loop;
	run_team(&own, threads > 0 ? threads : 0, loop.count > 0);
	va_end(arguments);
}
