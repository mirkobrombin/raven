/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the application a process says it belongs to. It stands where the title it was started with does, with a flag
 * that says so, and a shortcut that names an application starts its program with it there. */
#include "shell.h"

#include <winternl.h>

#define TITLE_IS_APPLICATION 0x1000
#define NOT_FOR_PINNING 0x4000
#define LONGEST_NAME 128

/* The start of the process: the standard handles, folders and names stand before the place and look of its first window. */
typedef struct {
	ULONG size, used, flags, debug_flags;
	HANDLE console;
	ULONG console_flags;
	HANDLE input, output, error;
	UNICODE_STRING folder;
	HANDLE folder_handle;
	UNICODE_STRING libraries, image, command;
	void *environment;
	ULONG x, y, width, height, columns, rows, colours, window_flags, show;
	UNICODE_STRING title;
} StartParameters;

static StartParameters *start_parameters(void)
{
	return (StartParameters *)NtCurrentTeb()->ProcessEnvironmentBlock->ProcessParameters;
}

HRESULT WINAPI SetCurrentProcessExplicitAppUserModelID(PCWSTR id)
{
	static SRWLOCK lock = SRWLOCK_INIT;
	StartParameters *const start = start_parameters();
	const int length = id ? lstrlenW(id) : 0;
	WCHAR *kept;
	if (!length || length >= LONGEST_NAME)
		return E_INVALIDARG;
	kept = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof *kept);
	if (!kept)
		return E_OUTOFMEMORY;
	lstrcpyW(kept, id);
	/* What the title was may still be read by whoever took its address, so it stays. */
	AcquireSRWLockExclusive(&lock);
	start->title.Buffer = kept;
	start->title.Length = (USHORT)(length * sizeof *kept);
	start->title.MaximumLength = start->title.Length + sizeof *kept;
	start->window_flags = (start->window_flags & ~STARTF_TITLEISLINKNAME) | TITLE_IS_APPLICATION | NOT_FOR_PINNING;
	ReleaseSRWLockExclusive(&lock);
	return S_OK;
}

HRESULT WINAPI GetCurrentProcessExplicitAppUserModelID(PWSTR *id)
{
	const StartParameters *const start = start_parameters();
	*id = NULL;
	if (!(start->window_flags & TITLE_IS_APPLICATION))
		return E_FAIL;
	*id = CoTaskMemAlloc(start->title.Length + sizeof **id);
	if (!*id)
		return E_OUTOFMEMORY;
	CopyMemory(*id, start->title.Buffer, start->title.Length);
	(*id)[start->title.Length / sizeof **id] = 0;
	return S_OK;
}
