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

#define ATOMIC(name, type, bits, given_type, expression) \
	void __cdecl _vcomp_atomic_##name(type *target, given_type given) \
	{ \
		CHANGE(type, bits, target, expression); \
	}

#define ATOMIC_INTEGERS(name, type, unsigned_type, count_type) \
	ATOMIC(add_i##name, type, type, type, old + given) \
	ATOMIC(sub_i##name, type, type, type, old - given) \
	ATOMIC(mul_i##name, type, type, type, old * given) \
	ATOMIC(div_i##name, type, type, type, old / given) \
	ATOMIC(div_ui##name, unsigned_type, unsigned_type, unsigned_type, old / given) \
	ATOMIC(and_i##name, type, type, type, old & given) \
	ATOMIC(or_i##name, type, type, type, old | given) \
	ATOMIC(xor_i##name, type, type, type, old ^ given) \
	ATOMIC(shl_i##name, type, type, count_type, old << given) \
	ATOMIC(shr_i##name, type, type, count_type, old >> given) \
	ATOMIC(shr_ui##name, unsigned_type, unsigned_type, count_type, old >> given)

ATOMIC_INTEGERS(1, signed char, unsigned char, UINT)
ATOMIC_INTEGERS(2, short, unsigned short, UINT)
ATOMIC_INTEGERS(4, int, unsigned, UINT)
ATOMIC_INTEGERS(8, LONGLONG, ULONGLONG, UINT)

#define ATOMIC_NUMBERS(name, type, bits) \
	ATOMIC(add_r##name, type, bits, type, old + given) \
	ATOMIC(sub_r##name, type, bits, type, old - given) \
	ATOMIC(mul_r##name, type, bits, type, old * given) \
	ATOMIC(div_r##name, type, bits, type, old / given)

ATOMIC_NUMBERS(4, float, int)
ATOMIC_NUMBERS(8, double, LONGLONG)

/* ---- reductions ---- */

/* The operation lies in the second byte of the flags; the first one describes the type, which the function's name says too. */
enum operation {
	OPERATION_ADD,
	OPERATION_SUBTRACT,         /* the threads gathered what to add */
	OPERATION_MULTIPLY,
	OPERATION_AND,
	OPERATION_OR,
	OPERATION_XOR,
	OPERATION_BOTH,
	OPERATION_EITHER
};

#define COMMON_OPERATIONS(type, bits) \
	case OPERATION_ADD: \
	case OPERATION_SUBTRACT: CHANGE(type, bits, target, old + given); break; \
	case OPERATION_MULTIPLY: CHANGE(type, bits, target, old * given); break; \
	case OPERATION_BOTH: CHANGE(type, bits, target, old && given); break; \
	case OPERATION_EITHER: CHANGE(type, bits, target, old ? old : !!given); break;

#define REDUCTION(name, type) \
	void __cdecl _vcomp_reduction_##name(UINT flags, type *target, type given) \
	{ \
		switch (flags >> 8 & 15) { \
		COMMON_OPERATIONS(type, type) \
		case OPERATION_AND: CHANGE(type, type, target, old & given); break; \
		case OPERATION_OR: CHANGE(type, type, target, old | given); break; \
		case OPERATION_XOR: CHANGE(type, type, target, old ^ given); break; \
		} \
	}

REDUCTION(i1, signed char)
REDUCTION(i2, short)
REDUCTION(i4, int)
REDUCTION(i8, LONGLONG)
REDUCTION(u1, unsigned char)
REDUCTION(u2, unsigned short)
REDUCTION(u4, unsigned)
REDUCTION(u8, ULONGLONG)

#define NUMBER_REDUCTION(name, type, bits) \
	void __cdecl _vcomp_reduction_##name(UINT flags, type *target, type given) \
	{ \
		switch (flags >> 8 & 15) { \
		COMMON_OPERATIONS(type, bits) \
		} \
	}

NUMBER_REDUCTION(r4, float, int)
NUMBER_REDUCTION(r8, double, LONGLONG)
