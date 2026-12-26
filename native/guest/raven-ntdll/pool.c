/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the thread pool, work items, registered waits, timer queues and fiber-local slots under their native names. */
#include "ntdll_private.h"

#define ALLOCATED(target, object) (*(target) = (object)) ? STATUS_SUCCESS : last_status()

NATIVE(NTSTATUS) TpAllocPool(TP_POOL **pool, void *reserved) { return ALLOCATED(pool, CreateThreadpool(reserved)); }
NATIVE(void) TpReleasePool(TP_POOL *pool) { CloseThreadpool(pool); }
NATIVE(void) TpSetPoolMaxThreads(TP_POOL *pool, ULONG count) { SetThreadpoolThreadMaximum(pool, count); }
NATIVE(BOOL) TpSetPoolMinThreads(TP_POOL *pool, ULONG count) { return SetThreadpoolThreadMinimum(pool, count); }
NATIVE(NTSTATUS) TpAllocCleanupGroup(TP_CLEANUP_GROUP **group) { return ALLOCATED(group, CreateThreadpoolCleanupGroup()); }
NATIVE(void) TpReleaseCleanupGroup(TP_CLEANUP_GROUP *group) { CloseThreadpoolCleanupGroup(group); }

NATIVE(void) TpReleaseCleanupGroupMembers(TP_CLEANUP_GROUP *group, BOOL cancel, void *context)
{
	CloseThreadpoolCleanupGroupMembers(group, cancel, context);
}

NATIVE(NTSTATUS) TpSimpleTryPost(PTP_SIMPLE_CALLBACK callback, void *context, TP_CALLBACK_ENVIRON *environment)
{
	return done(TrySubmitThreadpoolCallback(callback, context, environment));
}

NATIVE(NTSTATUS) TpAllocWork(TP_WORK **work, PTP_WORK_CALLBACK callback, void *context, TP_CALLBACK_ENVIRON *environment)
{
	return ALLOCATED(work, CreateThreadpoolWork(callback, context, environment));
}

NATIVE(void) TpPostWork(TP_WORK *work) { SubmitThreadpoolWork(work); }
NATIVE(void) TpWaitForWork(TP_WORK *work, BOOL cancel) { WaitForThreadpoolWorkCallbacks(work, cancel); }
NATIVE(void) TpReleaseWork(TP_WORK *work) { CloseThreadpoolWork(work); }

NATIVE(NTSTATUS) TpAllocTimer(TP_TIMER **timer, PTP_TIMER_CALLBACK callback, void *context, TP_CALLBACK_ENVIRON *environment)
{
	return ALLOCATED(timer, CreateThreadpoolTimer(callback, context, environment));
}

NATIVE(void) TpSetTimer(TP_TIMER *timer, LARGE_INTEGER *when, LONG period, LONG window)
{
	SetThreadpoolTimer(timer, (FILETIME *)when, period, window);
}

NATIVE(BOOL) TpIsTimerSet(TP_TIMER *timer) { return IsThreadpoolTimerSet(timer); }
NATIVE(void) TpWaitForTimer(TP_TIMER *timer, BOOL cancel) { WaitForThreadpoolTimerCallbacks(timer, cancel); }
NATIVE(void) TpReleaseTimer(TP_TIMER *timer) { CloseThreadpoolTimer(timer); }

NATIVE(NTSTATUS) TpAllocWait(TP_WAIT **wait, PTP_WAIT_CALLBACK callback, void *context, TP_CALLBACK_ENVIRON *environment)
{
	return ALLOCATED(wait, CreateThreadpoolWait(callback, context, environment));
}

NATIVE(void) TpSetWait(TP_WAIT *wait, HANDLE object, LARGE_INTEGER *timeout)
{
	SetThreadpoolWait(wait, object, (FILETIME *)timeout);
}

NATIVE(void) TpWaitForWait(TP_WAIT *wait, BOOL cancel) { WaitForThreadpoolWaitCallbacks(wait, cancel); }
NATIVE(void) TpReleaseWait(TP_WAIT *wait) { CloseThreadpoolWait(wait); }

NATIVE(NTSTATUS) TpCallbackMayRunLong(TP_CALLBACK_INSTANCE *instance)
{
	return CallbackMayRunLong(instance) ? STATUS_SUCCESS : STATUS_TOO_MANY_THREADS;
}

NATIVE(NTSTATUS) RtlQueueWorkItem(LPTHREAD_START_ROUTINE routine, void *context, ULONG flags)
{
	return done(QueueUserWorkItem(routine, context, flags));
}

NATIVE(NTSTATUS) RtlRegisterWait(HANDLE *wait, HANDLE object, WAITORTIMERCALLBACK callback, void *context, ULONG milliseconds, ULONG flags)
{
	return done(RegisterWaitForSingleObject(wait, object, callback, context, milliseconds, flags));
}

/* A wait whose callback still runs answers STATUS_PENDING. */
NATIVE(NTSTATUS) RtlDeregisterWait(HANDLE wait) { return done(UnregisterWait(wait)); }
NATIVE(NTSTATUS) RtlDeregisterWaitEx(HANDLE wait, HANDLE completed) { return done(UnregisterWaitEx(wait, completed)); }

NATIVE(NTSTATUS) RtlCreateTimerQueue(HANDLE *queue) { return ALLOCATED(queue, CreateTimerQueue()); }
NATIVE(NTSTATUS) RtlDeleteTimerQueueEx(HANDLE queue, HANDLE completed) { return done(DeleteTimerQueueEx(queue, completed)); }

NATIVE(NTSTATUS) RtlCreateTimer(HANDLE queue, HANDLE *timer, WAITORTIMERCALLBACK callback, void *context, ULONG due, ULONG period, ULONG flags)
{
	return done(CreateTimerQueueTimer(timer, queue, callback, context, due, period, flags));
}

NATIVE(NTSTATUS) RtlUpdateTimer(HANDLE queue, HANDLE timer, ULONG due, ULONG period)
{
	return done(ChangeTimerQueueTimer(queue, timer, due, period));
}

NATIVE(NTSTATUS) RtlDeleteTimer(HANDLE queue, HANDLE timer, HANDLE completed)
{
	return done(DeleteTimerQueueTimer(queue, timer, completed));
}

NATIVE(NTSTATUS) RtlFlsAlloc(PFLS_CALLBACK_FUNCTION callback, ULONG *index)
{
	*index = FlsAlloc(callback);
	return *index == FLS_OUT_OF_INDEXES ? STATUS_NO_MEMORY : STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlFlsFree(ULONG index) { return done(FlsFree(index)); }
NATIVE(NTSTATUS) RtlFlsSetValue(ULONG index, void *value) { return done(FlsSetValue(index, value)); }

NATIVE(NTSTATUS) RtlFlsGetValue(ULONG index, void **value)
{
	SetLastError(ERROR_SUCCESS);
	*value = FlsGetValue(index);
	return *value || !GetLastError() ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

/* Whether the timer was set before; without a time it is stopped. */
NATIVE(BOOL) TpSetTimerEx(TP_TIMER *timer, LARGE_INTEGER *when, LONG period, LONG window)
{
	return SetThreadpoolTimerEx(timer, (FILETIME *)when, period, window);
}

NATIVE(NTSTATUS) TpSetPoolStackInformation(TP_POOL *pool, TP_POOL_STACK_INFORMATION *sizes) { return done(SetThreadpoolStackInformation(pool, sizes)); }
NATIVE(NTSTATUS) TpQueryPoolStackInformation(TP_POOL *pool, TP_POOL_STACK_INFORMATION *sizes) { return done(QueryThreadpoolStackInformation(pool, sizes)); }
