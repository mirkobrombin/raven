/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: what a thread pool callback asks to be done once it returns.
 *
 * A callback's instance is a block of eight pointers, zero when the callback starts. The first one becomes the routine below, which the
 * pool's threads call after the callback when it is there; the others are what it acts on. A callback that has a thread of its own ends
 * with that thread, whose fiber-local slot runs the same routine. */
#include "ntdll_private.h"

enum { ROUTINE, SECTION, MUTEX, SEMAPHORE, COUNT, EVENT, MODULE, FIELDS };

static DWORD slot = FLS_OUT_OF_INDEXES;

/* In the order Windows has: what others wait for is let go before the library whose code asked for it. */
static void WINAPI callback_returned(ULONG_PTR *instance)
{
	ULONG_PTR fields[FIELDS];
	CopyMemory(fields, instance, sizeof fields);
	ZeroMemory(instance, sizeof fields);
	FlsSetValue(slot, NULL);
	if (fields[SECTION])
		LeaveCriticalSection((CRITICAL_SECTION *)fields[SECTION]);
	if (fields[MUTEX])
		ReleaseMutex((HANDLE)fields[MUTEX]);
	if (fields[SEMAPHORE])
		ReleaseSemaphore((HANDLE)fields[SEMAPHORE], (LONG)fields[COUNT], NULL);
	if (fields[EVENT])
		SetEvent((HANDLE)fields[EVENT]);
	if (fields[MODULE])
		FreeLibrary((HMODULE)fields[MODULE]);
}

static void WINAPI thread_ended(void *instance)
{
	if (instance && *(ULONG_PTR *)instance)
		callback_returned(instance);
}

static void ask(TP_CALLBACK_INSTANCE *instance, int field, ULONG_PTR value)
{
	ULONG_PTR *fields = (ULONG_PTR *)instance;
	if (slot == FLS_OUT_OF_INDEXES) {
		const DWORD made = FlsAlloc(thread_ended);
		if (InterlockedCompareExchange((LONG *)&slot, (LONG)made, (LONG)FLS_OUT_OF_INDEXES) != (LONG)FLS_OUT_OF_INDEXES)
			FlsFree(made);
	}
	if (FlsGetValue(slot) != instance) {
		ZeroMemory(fields, FIELDS * sizeof *fields);
		FlsSetValue(slot, instance);
	}
	fields[field] = value;
	fields[ROUTINE] = (ULONG_PTR)callback_returned;
}

NATIVE(void) TpCallbackSetEventOnCompletion(TP_CALLBACK_INSTANCE *instance, HANDLE event) { ask(instance, EVENT, (ULONG_PTR)event); }
NATIVE(void) TpCallbackReleaseMutexOnCompletion(TP_CALLBACK_INSTANCE *instance, HANDLE mutex) { ask(instance, MUTEX, (ULONG_PTR)mutex); }
NATIVE(void) TpCallbackUnloadDllOnCompletion(TP_CALLBACK_INSTANCE *instance, HMODULE module) { ask(instance, MODULE, (ULONG_PTR)module); }

NATIVE(void) TpCallbackReleaseSemaphoreOnCompletion(TP_CALLBACK_INSTANCE *instance, HANDLE semaphore, DWORD count)
{
	ask(instance, COUNT, count);
	ask(instance, SEMAPHORE, (ULONG_PTR)semaphore);
}

NATIVE(void) TpCallbackLeaveCriticalSectionOnCompletion(TP_CALLBACK_INSTANCE *instance, CRITICAL_SECTION *section)
{
	ask(instance, SECTION, (ULONG_PTR)section);
}

/* The names kernel32 has for the same calls. */
NATIVE(void) SetEventWhenCallbackReturns(TP_CALLBACK_INSTANCE *instance, HANDLE event) { TpCallbackSetEventOnCompletion(instance, event); }
NATIVE(void) ReleaseMutexWhenCallbackReturns(TP_CALLBACK_INSTANCE *instance, HANDLE mutex) { TpCallbackReleaseMutexOnCompletion(instance, mutex); }
NATIVE(void) FreeLibraryWhenCallbackReturns(TP_CALLBACK_INSTANCE *instance, HMODULE module) { TpCallbackUnloadDllOnCompletion(instance, module); }

NATIVE(void) ReleaseSemaphoreWhenCallbackReturns(TP_CALLBACK_INSTANCE *instance, HANDLE semaphore, DWORD count)
{
	TpCallbackReleaseSemaphoreOnCompletion(instance, semaphore, count);
}

NATIVE(void) LeaveCriticalSectionWhenCallbackReturns(TP_CALLBACK_INSTANCE *instance, CRITICAL_SECTION *section)
{
	TpCallbackLeaveCriticalSectionOnCompletion(instance, section);
}

/* The callback goes on, but a wait for the pool's callbacks no longer waits for it; here it does, which is only slower. */
NATIVE(void) TpDisassociateCallback(TP_CALLBACK_INSTANCE *instance) {}
NATIVE(void) DisassociateCurrentThreadFromCallback(TP_CALLBACK_INSTANCE *instance) {}
