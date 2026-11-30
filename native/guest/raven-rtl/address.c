/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* Waits on an address, run in the guest as Windows runs them in user mode: a thread that waits enters a list of the address's bucket
 * with a word of its own on its stack and sleeps on that word, and a wake takes waiters off the list, in the order they came, and wakes
 * their words. A value that changes without a wake wakes nobody, as on Windows.
 *
 * A thread sleeps with the kernel's futex, which it reaches through its selector of Syscall User Dispatch: the runtime writes its
 * address in the TEB of every thread that has a task of its own the agent holds (see linux_side.h). A thread without one, as in a
 * process whose threads take turns on one task, waits and wakes through the runtime instead. Such threads either are all of the
 * process's or come before the agent holds any, so a waiter of the runtime only has to be found by wakes, which ask the runtime as well
 * while one waits there. */

#define TEB_SELECTOR (*(volatile UCHAR *volatile *)((PUCHAR)NtCurrentTeb() + 0x308))

#define LINUX_SCHED_YIELD 24
#define LINUX_FUTEX 202
#define LINUX_CLOCK_GETTIME 228
#define FUTEX_WAKE_PRIVATE 129
#define FUTEX_WAIT_BITSET_PRIVATE 137
#define FUTEX_CLOCK_REALTIME 256
#define LINUX_ETIMEDOUT 110
#define LINUX_CLOCK_MONOTONIC 1

/* The runtime's waits on an address, which serve a thread without a selector. */
NTSTATUS NTAPI RavenRuntimeWaitOnAddress(volatile VOID *address, PVOID compare, SIZE_T size, PLARGE_INTEGER timeout);
VOID NTAPI RavenRuntimeWakeAddressSingle(PVOID address);
VOID NTAPI RavenRuntimeWakeAddressAll(PVOID address);

struct linux_time { LONGLONG seconds, nanoseconds; };

struct waiter {
	struct waiter *next;
	volatile VOID *address;
	volatile LONG woken;
};

struct bucket {
	volatile LONG lock;
	struct waiter *first, *last;
};

static struct bucket buckets[256];
/* Threads waiting in the runtime. */
static volatile LONG runtime_waiters;

/* A Linux system call from Windows code: its selector lets the call through and is put back after it. */
static LONG_PTR linux_call(volatile UCHAR *selector, LONG_PTR number, LONG_PTR first, LONG_PTR second, LONG_PTR third, LONG_PTR fourth,
	LONG_PTR fifth, LONG_PTR sixth)
{
	register LONG_PTR r10 __asm__("r10") = fourth, r8 __asm__("r8") = fifth, r9 __asm__("r9") = sixth;
	const UCHAR previous = *selector;
	LONG_PTR result;
	*selector = 0;
	__asm__ volatile("syscall" : "=a"(result) : "a"(number), "D"(first), "S"(second), "d"(third), "r"(r10), "r"(r8), "r"(r9)
		: "rcx", "r11", "memory");
	*selector = previous;
	return result;
}

static struct bucket *bucket_of(volatile VOID *address)
{
	return &buckets[((ULONG_PTR)address * 0x9e3779b97f4a7c15ULL) >> 56];
}

/* The list is held for a few instructions; a holder the runtime paused meanwhile lets the others yield. */
static void bucket_lock(struct bucket *bucket, volatile UCHAR *selector)
{
	for (ULONG spins = 0; __atomic_exchange_n(&bucket->lock, 1, __ATOMIC_ACQUIRE);)
		while (__atomic_load_n(&bucket->lock, __ATOMIC_RELAXED))
			if (++spins % 1024)
				YieldProcessor();
			else
				linux_call(selector, LINUX_SCHED_YIELD, 0, 0, 0, 0, 0, 0);
}

static void bucket_unlock(struct bucket *bucket)
{
	__atomic_store_n(&bucket->lock, 0, __ATOMIC_RELEASE);
}

NTSTATUS NTAPI RavenRtlWaitOnAddress(volatile VOID *address, PVOID compare, SIZE_T size, PLARGE_INTEGER timeout)
{
	NTSTATUS status;
	__atomic_add_fetch(&runtime_waiters, 1, __ATOMIC_SEQ_CST);
	status = RavenRuntimeWaitOnAddress(address, compare, size, timeout);
	__atomic_sub_fetch(&runtime_waiters, 1, __ATOMIC_SEQ_CST);
	return status;
}

/* Wakes the first waiter on the address, or every one: each is marked under the list's lock, so it cannot leave meanwhile, and its word
 * is woken after; a word whose waiter has gone on already wakes nobody who would not look at its own word again. */
static void wake(PVOID address, BOOLEAN all)
{
	volatile UCHAR *const selector = TEB_SELECTOR;
	if (!selector) {
		if (all)
			RavenRuntimeWakeAddressAll(address);
		else
			RavenRuntimeWakeAddressSingle(address);
		return;
	}
	struct bucket *const bucket = bucket_of(address);
	volatile LONG *words[64];
	ULONG count = 0;
	BOOLEAN more;
	do {
		struct waiter **link = &bucket->first, *previous = NULL;
		more = FALSE;
		bucket_lock(bucket, selector);
		while (*link) {
			struct waiter *const waiter = *link;
			if (waiter->address != address) {
				previous = waiter;
				link = &waiter->next;
				continue;
			}
			if (count == sizeof words / sizeof *words) {
				more = TRUE;
				break;
			}
			*link = waiter->next;
			if (bucket->last == waiter)
				bucket->last = previous;
			words[count++] = &waiter->woken;
			__atomic_store_n(&waiter->woken, 1, __ATOMIC_RELEASE);
			if (!all)
				break;
		}
		bucket_unlock(bucket);
		for (ULONG index = 0; index < count; ++index)
			linux_call(selector, LINUX_FUTEX, (LONG_PTR)words[index], FUTEX_WAKE_PRIVATE, 1, 0, 0, 0);
		if (!all && count)
			return;
		count = 0;
	} while (more);
	/* The waker changed the value before it woke; a waiter of the runtime counted after this read compares the new value. */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (__atomic_load_n(&runtime_waiters, __ATOMIC_SEQ_CST)) {
		if (all)
			RavenRuntimeWakeAddressAll(address);
		else
			RavenRuntimeWakeAddressSingle(address);
	}
}

VOID NTAPI RavenRtlWakeAddressSingle(PVOID address)
{
	wake(address, FALSE);
}

VOID NTAPI RavenRtlWakeAddressAll(PVOID address)
{
	wake(address, TRUE);
}
