/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <windows.h>

/* The kernel32 functions a 32-bit program calls most often, run in the guest as Windows runs them in user mode. The runtime forwards
 * kernel32's exports of these names here; what needs the runtime goes on to its own functions, which kernelbase exports under the same
 * names (x86-kernelbase.def). */

#define TEB32(offset) __readfsdword(offset)
#define LAST_ERROR 0x34

/* ---- critical sections: the program's own memory says who holds one. LockCount is -1 while it is free, -2 while a thread holds it and
   -6 while others also wait for it in the runtime, which marks it so. ---- */
#define SECTION_FREE (-1)
#define SECTION_HELD (-2)

static BOOL section_taken(PRTL_CRITICAL_SECTION section, HANDLE self)
{
	if (section->OwningThread == self) {
		section->RecursionCount++;
		return TRUE;
	}
	if (InterlockedCompareExchange(&section->LockCount, SECTION_HELD, SECTION_FREE) != SECTION_FREE)
		return FALSE;
	section->OwningThread = self;
	section->RecursionCount = 1;
	return TRUE;
}

VOID WINAPI raven_enter_section(PRTL_CRITICAL_SECTION section)
{
	if (!section_taken(section, (HANDLE)TEB32(0x24)))
		EnterCriticalSection(section);
}

BOOL WINAPI raven_try_section(PRTL_CRITICAL_SECTION section)
{
	/* A count that is not negative is of memory nobody set up, which the runtime takes for a free section. */
	return section_taken(section, (HANDLE)TEB32(0x24)) || (section->LockCount >= 0 && TryEnterCriticalSection(section));
}

VOID WINAPI raven_leave_section(PRTL_CRITICAL_SECTION section)
{
	if (section->RecursionCount > 1) {
		section->RecursionCount--;
		return;
	}
	section->RecursionCount = 0;
	section->OwningThread = NULL;
	if (InterlockedCompareExchange(&section->LockCount, SECTION_FREE, SECTION_HELD) != SECTION_HELD)
		LeaveCriticalSection(section);
}

/* ---- the thread's own block ---- */
DWORD WINAPI raven_last_error(VOID) { return TEB32(LAST_ERROR); }
VOID WINAPI raven_set_last_error(DWORD error) { __writefsdword(LAST_ERROR, error); }
DWORD WINAPI raven_thread_id(VOID) { return TEB32(0x24); }
DWORD WINAPI raven_process_id(VOID) { return TEB32(0x20); }
