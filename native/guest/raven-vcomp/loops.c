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
