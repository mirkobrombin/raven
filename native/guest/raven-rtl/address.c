/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* Waits on an address, which the runtime serves: a waiter wakes when another thread calls a wake on the address. A thread that has a
 * task of its own can make Linux system calls through its selector of Syscall User Dispatch, whose address the runtime writes in its
 * TEB (see linux_side.h); waiters on an address are listed by bucket. */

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

VOID NTAPI RavenRtlWakeAddressSingle(PVOID address)
{
	RavenRuntimeWakeAddressSingle(address);
}

VOID NTAPI RavenRtlWakeAddressAll(PVOID address)
{
	RavenRuntimeWakeAddressAll(address);
}
