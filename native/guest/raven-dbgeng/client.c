/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbgeng.h"
#include <winternl.h>

/* The client: which process is looked at, and where what the engine says goes. */

NTSTATUS NTAPI NtSuspendProcess(HANDLE process);
NTSTATUS NTAPI NtResumeProcess(HANDLE process);

target looked_at;
LONG clients;
static SRWLOCK attaching = SRWLOCK_INIT;

/* With the lock held. */
static void let_go(void)
{
	if (!looked_at.process)
		return;
	SymCleanup(looked_at.process);
	if (looked_at.held)
		NtResumeProcess(looked_at.process);
	CloseHandle(looked_at.process);
	ZeroMemory(&looked_at, sizeof looked_at);
}

ULONG STDMETHODCALLTYPE face_keep(face *this) { return (ULONG)InterlockedIncrement(&this->of->references); }

ULONG STDMETHODCALLTYPE face_drop(face *this)
{
	client *const of = this->of;
	const LONG left = InterlockedDecrement(&of->references);
	if (left)
		return (ULONG)left;
	if (of->output)
		of->output->lpVtbl->Release(of->output);
	if (of->events)
		of->events->lpVtbl->Release(of->events);
	HeapFree(GetProcessHeap(), 0, of);
	AcquireSRWLockExclusive(&attaching);
	/* Nobody is left to let a process go that was held. */
	if (!InterlockedDecrement(&clients))
		let_go();
	ReleaseSRWLockExclusive(&attaching);
	return 0;
}

/* Only without the debugging interface: the process is read, and held still unless the caller asks to leave it running. The calling
 * process cannot be held, for the caller is in it. */
static METHOD attach(face *this, ULONG64 server, ULONG id, ULONG flags)
{
	const DWORD access = PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_SUSPEND_RESUME;
	HRESULT result = S_OK;
	if (server || !(flags & DEBUG_ATTACH_NONINVASIVE))
		return E_NOTIMPL;
	const BOOL hold = !(flags & DEBUG_ATTACH_NONINVASIVE_NO_SUSPEND);
	if (hold && id == GetCurrentProcessId())
		return E_INVALIDARG;
	AcquireSRWLockExclusive(&attaching);
	if (looked_at.process && looked_at.id == id) {
		/* What it loaded since is looked for again. */
		SymRefreshModuleList(looked_at.process);
	} else {
		let_go();
		looked_at.process = OpenProcess(access, FALSE, id);
		if (!looked_at.process) {
			result = last_failure();
		} else {
			looked_at.id = id;
			looked_at.held = hold && NtSuspendProcess(looked_at.process) >= 0;
			SymSetOptions(SYMOPT_CASE_INSENSITIVE | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_OMAP_FIND_NEAREST |
				SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_AUTO_PUBLICS);
			if (!SymInitialize(looked_at.process, NULL, TRUE)) {
				result = last_failure();
				let_go();
			}
		}
	}
	ReleaseSRWLockExclusive(&attaching);
	return result;
}

static METHOD detach(face *this)
{
	AcquireSRWLockExclusive(&attaching);
	let_go();
	ReleaseSRWLockExclusive(&attaching);
	return S_OK;
}

