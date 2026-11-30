/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* Waits on an address, which the runtime serves: a waiter wakes when another thread calls a wake on the address. */

/* The runtime's waits on an address. */
NTSTATUS NTAPI RavenRuntimeWaitOnAddress(volatile VOID *address, PVOID compare, SIZE_T size, PLARGE_INTEGER timeout);
VOID NTAPI RavenRuntimeWakeAddressSingle(PVOID address);
VOID NTAPI RavenRuntimeWakeAddressAll(PVOID address);

/* Threads waiting in the runtime. */
static volatile LONG runtime_waiters;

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
