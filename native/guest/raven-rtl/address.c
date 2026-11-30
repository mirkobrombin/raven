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

static BOOLEAN same_value(volatile VOID *address, const VOID *compare, SIZE_T size)
{
	switch (size) {
	case 1: return *(volatile UCHAR *)address == *(const UCHAR *)compare;
	case 2: return *(volatile USHORT *)address == *(const USHORT *)compare;
	case 4: return *(volatile ULONG *)address == *(const ULONG *)compare;
	default: return *(volatile ULONG64 *)address == *(const ULONG64 *)compare;
	}
}

/* The waiter leaves the list when its time is out, unless a wake took it off meanwhile. */
static BOOLEAN leave(struct bucket *bucket, struct waiter *self, volatile UCHAR *selector)
{
	struct waiter **link = &bucket->first, *previous = NULL;
	bucket_lock(bucket, selector);
	if (__atomic_load_n(&self->woken, __ATOMIC_ACQUIRE)) {
		bucket_unlock(bucket);
		return FALSE;
	}
	for (; *link && *link != self; link = &(*link)->next)
		previous = *link;
	if (*link) {
		*link = self->next;
		if (bucket->last == self)
			bucket->last = previous;
	}
	bucket_unlock(bucket);
	return TRUE;
}

NTSTATUS NTAPI RavenRtlWaitOnAddress(volatile VOID *address, PVOID compare, SIZE_T size, PLARGE_INTEGER timeout)
{
	volatile UCHAR *const selector = TEB_SELECTOR;
	if (size != 1 && size != 2 && size != 4 && size != 8)
		return STATUS_INVALID_PARAMETER;
	if (!selector) {
		NTSTATUS status;
		__atomic_add_fetch(&runtime_waiters, 1, __ATOMIC_SEQ_CST);
		status = RavenRuntimeWaitOnAddress(address, compare, size, timeout);
		__atomic_sub_fetch(&runtime_waiters, 1, __ATOMIC_SEQ_CST);
		return status;
	}
	/* NT time-outs: none waits for ever, a negative one is relative in 100 ns units, a positive one a system time since 1601. */
	struct linux_time until = {0, 0}, *deadline = NULL;
	LONG_PTR operation = FUTEX_WAIT_BITSET_PRIVATE;
	if (timeout && timeout->QuadPart < 0) {
		linux_call(selector, LINUX_CLOCK_GETTIME, LINUX_CLOCK_MONOTONIC, (LONG_PTR)&until, 0, 0, 0, 0);
		const LONGLONG span = -timeout->QuadPart;
		until.seconds += span / 10000000 + (until.nanoseconds + span % 10000000 * 100) / 1000000000;
		until.nanoseconds = (until.nanoseconds + span % 10000000 * 100) % 1000000000;
		deadline = &until;
	} else if (timeout && timeout->QuadPart > 0) {
		const LONGLONG unix_time = timeout->QuadPart - 116444736000000000LL;
		until.seconds = unix_time > 0 ? unix_time / 10000000 : 0;
		until.nanoseconds = unix_time > 0 ? unix_time % 10000000 * 100 : 0;
		deadline = &until;
		operation |= FUTEX_CLOCK_REALTIME;
	}
	struct bucket *const bucket = bucket_of(address);
	struct waiter self = {NULL, address, 0};
	bucket_lock(bucket, selector);
	if (!same_value(address, compare, size)) {
		bucket_unlock(bucket);
		return STATUS_SUCCESS;
	}
	if (timeout && !timeout->QuadPart) {
		bucket_unlock(bucket);
		return STATUS_TIMEOUT;
	}
	if (bucket->last)
		bucket->last->next = &self;
	else
		bucket->first = &self;
	bucket->last = &self;
	bucket_unlock(bucket);
	/* A pause, an APC or a stray wake ends the sleep early; only the word or the deadline ends the wait. */
	while (!__atomic_load_n(&self.woken, __ATOMIC_ACQUIRE)) {
		const LONG_PTR slept = linux_call(selector, LINUX_FUTEX, (LONG_PTR)&self.woken, operation, 0, (LONG_PTR)deadline, 0, -1);
		if (slept == -LINUX_ETIMEDOUT)
			return leave(bucket, &self, selector) ? STATUS_TIMEOUT : STATUS_SUCCESS;
	}
	return STATUS_SUCCESS;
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
