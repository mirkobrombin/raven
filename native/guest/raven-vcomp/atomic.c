/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Locks, critical sections, and the changes of one value that threads make at once. */
#include "vcomp.h"

/* A program's lock is as wide as a pointer and is only handed to these functions, so it is the lock itself. */
void __cdecl omp_init_lock(void **lock) { InitializeSRWLock((SRWLOCK *)lock); }
void __cdecl omp_destroy_lock(void **lock) {}
void __cdecl omp_set_lock(void **lock) { AcquireSRWLockExclusive((SRWLOCK *)lock); }
void __cdecl omp_unset_lock(void **lock) { ReleaseSRWLockExclusive((SRWLOCK *)lock); }
int __cdecl omp_test_lock(void **lock) { return TryAcquireSRWLockExclusive((SRWLOCK *)lock); }

/* The word the compiler keeps for a critical section begins as nothing; the program leaves the section by what it holds then. */
void __cdecl _vcomp_enter_critsect(SRWLOCK **section)
{
	SRWLOCK *own = *section;
	if (!own) {
		SRWLOCK *const made = ALLOC(sizeof *made);
		own = InterlockedCompareExchangePointer((void **)section, made, NULL);
		if (own)
			FREE(made);
		else
			own = made;
	}
	AcquireSRWLockExclusive(own);
}

void __cdecl _vcomp_leave_critsect(SRWLOCK *section) { ReleaseSRWLockExclusive(section); }

typedef struct {
	SRWLOCK lock;
	DWORD owner;
	int depth;
} nest_lock;

void __cdecl omp_init_nest_lock(nest_lock **lock) { *lock = ALLOC(sizeof **lock); }

void __cdecl omp_destroy_nest_lock(nest_lock **lock)
{
	FREE(*lock);
	*lock = NULL;
}

int __cdecl omp_test_nest_lock(nest_lock **lock)
{
	nest_lock *const own = *lock;
	if (own->owner != GetCurrentThreadId()) {
		if (!TryAcquireSRWLockExclusive(&own->lock))
			return 0;
		own->owner = GetCurrentThreadId();
	}
	return ++own->depth;
}

void __cdecl omp_set_nest_lock(nest_lock **lock)
{
	nest_lock *const own = *lock;
	if (own->owner != GetCurrentThreadId()) {
		AcquireSRWLockExclusive(&own->lock);
		own->owner = GetCurrentThreadId();
	}
	++own->depth;
}

void __cdecl omp_unset_nest_lock(nest_lock **lock)
{
	nest_lock *const own = *lock;
	if (--own->depth)
		return;
	own->owner = 0;
	ReleaseSRWLockExclusive(&own->lock);
}

/* ---- atomic changes ---- */

/* `bits` is the whole number as wide as the value, which the processor exchanges. */
#define CHANGE(type, bits, target, expression) \
	do { \
		union { \
			type value; \
			bits raw; \
		} before, after; \
		before.raw = *(volatile bits *)(target); \
		for (;;) { \
			const type old = before.value; \
			after.value = (type)(expression); \
			const bits found = __sync_val_compare_and_swap((volatile bits *)(target), before.raw, after.raw); \
			if (found == before.raw) \
				break; \
			before.raw = found; \
		} \
	} while (0)
