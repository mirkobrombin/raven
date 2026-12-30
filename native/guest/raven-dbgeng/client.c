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

static METHOD end_session(face *this, ULONG how)
{
	if (how == DEBUG_END_ACTIVE_TERMINATE && looked_at.process && !TerminateProcess(looked_at.process, 1))
		return last_failure();
	return detach(this);
}

static METHOD exit_code(face *this, ULONG *code)
{
	if (!looked_at.ready)
		return E_UNEXPECTED;
	return !code ? E_INVALIDARG : !GetExitCodeProcess(looked_at.process, code) ? last_failure() : *code == STILL_ACTIVE ? S_FALSE : S_OK;
}

static METHOD create_client(face *this, void **out) { return DebugCreate(&IID_IDebugClient, out); }

static METHOD output_callbacks(face *this, IDebugOutputCallbacks **out)
{
	if (!out)
		return E_INVALIDARG;
	if ((*out = this->of->output))
		(*out)->lpVtbl->AddRef(*out);
	return S_OK;
}

static METHOD set_output_callbacks(face *this, IDebugOutputCallbacks *callbacks)
{
	if (callbacks)
		callbacks->lpVtbl->AddRef(callbacks);
	IDebugOutputCallbacks *const before = InterlockedExchangePointer((void **)&this->of->output, callbacks);
	if (before)
		before->lpVtbl->Release(before);
	return S_OK;
}

static METHOD output_mask(face *this, ULONG *mask) { return mask ? *mask = this->of->output_mask, S_OK : E_INVALIDARG; }

static METHOD set_output_mask(face *this, ULONG mask)
{
	this->of->output_mask = mask;
	return S_OK;
}

static METHOD event_callbacks(face *this, IDebugEventCallbacks **out)
{
	if (!out)
		return E_INVALIDARG;
	if ((*out = this->of->events))
		(*out)->lpVtbl->AddRef(*out);
	return S_OK;
}

static METHOD set_event_callbacks(face *this, IDebugEventCallbacks *callbacks)
{
	if (callbacks)
		callbacks->lpVtbl->AddRef(callbacks);
	IDebugEventCallbacks *const before = InterlockedExchangePointer((void **)&this->of->events, callbacks);
	if (before)
		before->lpVtbl->Release(before);
	return S_OK;
}

static METHOD flush(face *this) { return S_OK; }

const void *const client_methods[] = {
	FACE_METHODS,
	NONE(AttachKernel, 3), NONE(GetKernelConnectionOptions, 4), NONE(SetKernelConnectionOptions, 2), NONE(StartProcessServer, 4),
	NONE(ConnectProcessServer, 3), NONE(DisconnectProcessServer, 3), NONE(GetRunningProcessSystemIds, 6),
	NONE(GetRunningProcessSystemIdByExecutableName, 6), NONE(GetRunningProcessDescription, 11), (const void *)attach, NONE(CreateProcess, 5),
	NONE(CreateProcessAndAttach, 7), NONE(GetProcessOptions, 2), NONE(AddProcessOptions, 2), NONE(RemoveProcessOptions, 2), NONE(SetProcessOptions, 2),
	NONE(OpenDumpFile, 2), NONE(WriteDumpFile, 3), NONE(ConnectSession, 3), NONE(StartServer, 2), NONE(OutputServers, 4), NONE(TerminateProcesses, 1),
	(const void *)detach, (const void *)end_session, (const void *)exit_code, NONE(DispatchCallbacks, 2), NONE(ExitDispatch, 2),
	(const void *)create_client, NONE(GetInputCallbacks, 2), NONE(SetInputCallbacks, 2), (const void *)output_callbacks,
	(const void *)set_output_callbacks, (const void *)output_mask, (const void *)set_output_mask, NONE(GetOtherOutputMask, 3),
	NONE(SetOtherOutputMask, 3), NONE(GetOutputWidth, 2), NONE(SetOutputWidth, 2), NONE(GetOutputLinePrefix, 4), NONE(SetOutputLinePrefix, 2),
	NONE(GetIdentity, 4), NONE(OutputIdentity, 4), (const void *)event_callbacks, (const void *)set_event_callbacks, (const void *)flush,
};
