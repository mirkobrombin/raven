/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: one-time initialization, shared and exclusive resources, barriers, and the locks of the process and the loader. */
#include "ntdll_private.h"

__declspec(dllimport) NTSTATUS NTAPI RtlWaitOnAddress(const void *address, const void *compare, SIZE_T size, const LARGE_INTEGER *timeout);
__declspec(dllimport) void NTAPI RtlWakeAddressAll(const void *address);

static NTSTATUS once_status(BOOL worked)
{
	return worked ? STATUS_SUCCESS : GetLastError() == ERROR_INVALID_PARAMETER ? STATUS_INVALID_PARAMETER : STATUS_UNSUCCESSFUL;
}

NATIVE(void) RtlRunOnceInitialize(INIT_ONCE *once)
{
	InitOnceInitialize(once);
}

/* STATUS_PENDING asks the caller to initialize and then to complete. */
NATIVE(NTSTATUS) RtlRunOnceBeginInitialize(INIT_ONCE *once, ULONG flags, void **context)
{
	BOOL pending = FALSE;
	const NTSTATUS status = once_status(InitOnceBeginInitialize(once, flags, &pending, context));
	return NT_SUCCESS(status) && pending ? STATUS_PENDING : status;
}

NATIVE(NTSTATUS) RtlRunOnceComplete(INIT_ONCE *once, ULONG flags, void *context)
{
	return once_status(InitOnceComplete(once, flags, context));
}

NATIVE(NTSTATUS) RtlRunOnceExecuteOnce(INIT_ONCE *once, PINIT_ONCE_FN routine, void *parameter, void **context)
{
	return once_status(InitOnceExecuteOnce(once, routine, parameter, context));
}

/* RTL_RESOURCE. The two semaphores of Windows are a condition variable here; the counters keep their places. */
typedef struct {
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE released;
	ULONG shared_waiters;
	HANDLE exclusive_semaphore;
	ULONG exclusive_waiters;
	LONG active;
	HANDLE owner;
	ULONG flags;
	void *debug;
} RTL_RESOURCE;

#define SELF ((HANDLE)(ULONG_PTR)GetCurrentThreadId())

NATIVE(void) RtlInitializeResource(RTL_RESOURCE *resource)
{
	ZeroMemory(resource, sizeof *resource);
	InitializeCriticalSection(&resource->lock);
}

NATIVE(void) RtlDeleteResource(RTL_RESOURCE *resource)
{
	DeleteCriticalSection(&resource->lock);
}

/* `active` counts the readers, or below zero the times its owner took it for itself. */
NATIVE(BOOLEAN) RtlAcquireResourceExclusive(RTL_RESOURCE *resource, BOOLEAN wait)
{
	EnterCriticalSection(&resource->lock);
	BOOLEAN free = !resource->active || (resource->active < 0 && resource->owner == SELF);
	if (!free && wait) {
		++resource->exclusive_waiters;
		while (resource->active)
			SleepConditionVariableCS(&resource->released, &resource->lock, INFINITE);
		--resource->exclusive_waiters;
		free = TRUE;
	}
	if (free) {
		--resource->active;
		resource->owner = SELF;
	}
	LeaveCriticalSection(&resource->lock);
	return free;
}

/* A thread that holds the resource for itself may read it too. */
NATIVE(BOOLEAN) RtlAcquireResourceShared(RTL_RESOURCE *resource, BOOLEAN wait)
{
	EnterCriticalSection(&resource->lock);
	const BOOL own = resource->active < 0 && resource->owner == SELF;
	BOOLEAN free = own || resource->active >= 0;
	if (!free && wait) {
		++resource->shared_waiters;
		while (resource->active < 0)
			SleepConditionVariableCS(&resource->released, &resource->lock, INFINITE);
		--resource->shared_waiters;
		free = TRUE;
	}
	if (free)
		resource->active += own ? -1 : 1;
	LeaveCriticalSection(&resource->lock);
	return free;
}

NATIVE(void) RtlReleaseResource(RTL_RESOURCE *resource)
{
	EnterCriticalSection(&resource->lock);
	resource->active += resource->active > 0 ? -1 : resource->active < 0 ? 1 : 0;
	if (!resource->active) {
		resource->owner = NULL;
		WakeAllConditionVariable(&resource->released);
	}
	LeaveCriticalSection(&resource->lock);
}

/* The barrier's words: the threads still to come, their number, how often it opened and the spins the program allows. */
typedef struct {
	LONG left, total;
	LONG_PTR opened, unused;
	LONG spins, inside;
} barrier;

C_ASSERT(sizeof(barrier) <= sizeof(SYNCHRONIZATION_BARRIER));

NATIVE(NTSTATUS) RtlInitBarrier(barrier *self, LONG total, LONG spins)
{
	if (!self || total < 1 || spins < -1)
		return STATUS_INVALID_PARAMETER;
	*self = (barrier){total, total, 0, 0, spins, 0};
	return STATUS_SUCCESS;
}

/* The last thread opens the barrier for the others and is the one told TRUE. */
NATIVE(BOOLEAN) RtlBarrier(barrier *self, ULONG flags)
{
	const LONG_PTR before = *(volatile LONG_PTR *)&self->opened;
	InterlockedIncrement(&self->inside);
	const BOOLEAN last = InterlockedDecrement(&self->left) == 0;
	if (last) {
		InterlockedExchange(&self->left, self->total);
		InterlockedExchangePointer((void **)&self->opened, (void *)(before + 1));
		RtlWakeAddressAll(&self->opened);
	} else {
		while (*(volatile LONG_PTR *)&self->opened == before)
			RtlWaitOnAddress(&self->opened, &before, sizeof before, NULL);
	}
	if (!InterlockedDecrement(&self->inside))
		RtlWakeAddressAll(&self->inside);
	return last;
}

/* Waits until every thread has left the barrier, so that its memory may go. */
NATIVE(NTSTATUS) RtlDeleteBarrier(barrier *self)
{
	LONG inside;
	while ((inside = *(volatile LONG *)&self->inside))
		RtlWaitOnAddress(&self->inside, &inside, sizeof inside, NULL);
	return STATUS_SUCCESS;
}

NATIVE(BOOL) InitializeSynchronizationBarrier(SYNCHRONIZATION_BARRIER *self, LONG total, LONG spins)
{
	const NTSTATUS status = RtlInitBarrier((barrier *)self, total, spins);
	if (!NT_SUCCESS(status))
		SetLastError(ERROR_INVALID_PARAMETER);
	return NT_SUCCESS(status);
}

NATIVE(BOOL) EnterSynchronizationBarrier(SYNCHRONIZATION_BARRIER *self, DWORD flags)
{
	return RtlBarrier((barrier *)self, flags);
}

NATIVE(BOOL) DeleteSynchronizationBarrier(SYNCHRONIZATION_BARRIER *self)
{
	RtlDeleteBarrier((barrier *)self);
	return TRUE;
}

static CRITICAL_SECTION process_lock, loader_lock;
static INIT_ONCE locks_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK make_locks(INIT_ONCE *once, void *parameter, void **context)
{
	InitializeCriticalSection(&process_lock);
	InitializeCriticalSection(&loader_lock);
	return TRUE;
}

static CRITICAL_SECTION *ready(CRITICAL_SECTION *lock)
{
	InitOnceExecuteOnce(&locks_once, make_locks, NULL, NULL);
	return lock;
}

NATIVE(void) RtlAcquirePebLock(void)
{
	EnterCriticalSection(ready(&process_lock));
}

NATIVE(void) RtlReleasePebLock(void)
{
	LeaveCriticalSection(ready(&process_lock));
}

#define LOCK_RAISES 1
#define LOCK_TRIES 2
#define LOCK_TAKEN 1
#define LOCK_BUSY 2

static NTSTATUS lock_failure(ULONG flags, NTSTATUS status)
{
	if (flags & LOCK_RAISES)
		RaiseException((DWORD)status, 0, 0, NULL);
	return status;
}

/* The lock keeps the threads that take it apart; the loader itself needs none, as it changes its lists between the program's calls. */
NATIVE(NTSTATUS) LdrLockLoaderLock(ULONG flags, ULONG *result, ULONG_PTR *cookie)
{
	if (result)
		*result = 0;
	if (cookie)
		*cookie = 0;
	if (flags & ~(LOCK_RAISES | LOCK_TRIES))
		return lock_failure(flags, STATUS_INVALID_PARAMETER_1);
	if (!result && (flags & LOCK_TRIES))
		return lock_failure(flags, STATUS_INVALID_PARAMETER_2);
	if (!cookie)
		return lock_failure(flags, STATUS_INVALID_PARAMETER_3);
	if (flags & LOCK_TRIES) {
		if (!TryEnterCriticalSection(ready(&loader_lock))) {
			*result = LOCK_BUSY;
			return STATUS_SUCCESS;
		}
	} else {
		EnterCriticalSection(ready(&loader_lock));
	}
	if (result)
		*result = LOCK_TAKEN;
	*cookie = GetCurrentThreadId();
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) LdrUnlockLoaderLock(ULONG flags, ULONG_PTR cookie)
{
	if (flags & ~LOCK_RAISES)
		return lock_failure(flags, STATUS_INVALID_PARAMETER_1);
	if (!cookie)
		return STATUS_SUCCESS;
	if (cookie != GetCurrentThreadId())
		return lock_failure(flags, STATUS_INVALID_PARAMETER_2);
	LeaveCriticalSection(ready(&loader_lock));
	return STATUS_SUCCESS;
}

NATIVE(BOOL) RtlIsCriticalSectionLocked(const CRITICAL_SECTION *section)
{
	return section->RecursionCount != 0;
}

NATIVE(BOOL) RtlIsCriticalSectionLockedByThread(const CRITICAL_SECTION *section)
{
	return section->RecursionCount != 0 && section->OwningThread == SELF;
}

NATIVE(ULONG) RtlSetCriticalSectionSpinCount(CRITICAL_SECTION *section, ULONG spins)
{
	return SetCriticalSectionSpinCount(section, spins);
}

NATIVE(ULONG) RtlGetCriticalSectionRecursionCount(const CRITICAL_SECTION *section)
{
	return RtlIsCriticalSectionLockedByThread(section) ? (ULONG)section->RecursionCount : 0;
}

/* A slim lock is one word: 1 held exclusively, 2 for each shared holder, and the top bit while a thread waits for it. */
#define SLIM_EXCLUSIVE ((ULONG_PTR)1)
#define SLIM_SHARED ((ULONG_PTR)2)
#define SLIM_WAITED ((ULONG_PTR)1 << (sizeof(ULONG_PTR) * 8 - 1))

/* The lock never stands free in between; those that wait look again, for the shared ones may now have it. */
NATIVE(void) RtlConvertSRWLockExclusiveToShared(SRWLOCK *lock)
{
	if ((ULONG_PTR)InterlockedExchangePointer(&lock->Ptr, (void *)SLIM_SHARED) & SLIM_WAITED)
		RtlWakeAddressAll(&lock->Ptr);
}

/* The only shared holder becomes the exclusive one; otherwise the caller's hold ends. */
NATIVE(BOOLEAN) RtlTryConvertSRWLockSharedToExclusiveOrRelease(SRWLOCK *lock)
{
	for (;;) {
		const ULONG_PTR value = (ULONG_PTR)lock->Ptr;
		if ((value & ~SLIM_WAITED) != SLIM_SHARED)
			break;
		if (InterlockedCompareExchangePointer(&lock->Ptr, (void *)(value - SLIM_SHARED + SLIM_EXCLUSIVE), (void *)value) == (void *)value)
			return TRUE;
	}
	ReleaseSRWLockShared(lock);
	return FALSE;
}

/* Waits until those that hold the lock now have let it go. */
NATIVE(void) RtlAcquireReleaseSRWLockExclusive(SRWLOCK *lock)
{
	AcquireSRWLockExclusive(lock);
	ReleaseSRWLockExclusive(lock);
}

/* The head of a list of entries: the first entry, and the depth in the low 16 bits under a sequence that each change advances. */
typedef struct {
	ULONG_PTR first, depth;
} list_head;

static BOOL exchange_head(list_head *head, list_head *seen, list_head next)
{
#ifdef _WIN64
	BOOLEAN same;
	__asm__ __volatile__("lock cmpxchg16b %1; sete %0" : "=q"(same), "+m"(*head), "+a"(seen->first), "+d"(seen->depth) : "b"(next.first), "c"(next.depth) : "cc", "memory");
	return same;
#else
	const LONG64 before = *(const LONG64 *)seen, found = __sync_val_compare_and_swap((volatile LONG64 *)head, before, (LONG64)((ULONG64)next.depth << 32 | next.first));
	seen->first = (ULONG_PTR)found;
	seen->depth = (ULONG_PTR)((ULONG64)found >> 32);
	return found == before;
#endif
}

/* Puts a chain of entries before those of a list at once; the entry that was the first, or NULL. */
NATIVE(SINGLE_LIST_ENTRY *) RtlInterlockedPushListSListEx(SLIST_HEADER *list, SINGLE_LIST_ENTRY *first, SINGLE_LIST_ENTRY *last, ULONG count)
{
	list_head *const head = (list_head *)list;
	list_head seen = *(volatile list_head *)head, next;
	do {
		last->Next = (SINGLE_LIST_ENTRY *)seen.first;
		next.first = (ULONG_PTR)first;
		next.depth = (seen.depth & ~(ULONG_PTR)0xffff) + 0x10000 + (((seen.depth & 0xffff) + count) & 0xffff);
	} while (!exchange_head(head, &seen, next));
	return (SINGLE_LIST_ENTRY *)seen.first;
}
