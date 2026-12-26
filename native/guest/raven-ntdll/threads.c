/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: processes and threads, their states and the calls queued to them, and memory locked or written out. */
#include "ntdll_private.h"
#include <tlhelp32.h>

typedef struct {
	HANDLE UniqueProcess, UniqueThread;
} CLIENT_ID;

/* PS_ATTRIBUTE_LIST: its whole size, then what the call takes or answers beside its parameters. */
typedef struct {
	SIZE_T length;
	struct {
		ULONG_PTR kind;
		SIZE_T size;
		void *value;
		SIZE_T *answered;
	} items[1];
} attribute_list;

#define ATTRIBUTE_CLIENT_ID 0x10003
#define CREATED_SUSPENDED 1

static BOOL own(HANDLE process)
{
	return GetProcessId(process) == GetCurrentProcessId();
}

static NTSTATUS start(HANDLE *thread, HANDLE process, SECURITY_ATTRIBUTES *security, void *routine, void *parameter, BOOL suspended, SIZE_T stack, DWORD *id)
{
	const DWORD flags = (suspended ? CREATE_SUSPENDED : 0) | (stack ? STACK_SIZE_PARAM_IS_A_RESERVATION : 0);
	*thread = own(process) ? CreateThread(security, stack, (LPTHREAD_START_ROUTINE)routine, parameter, flags, id) :
		CreateRemoteThread(process, security, stack, (LPTHREAD_START_ROUTINE)routine, parameter, flags, id);
	return done(*thread != NULL);
}

NATIVE(NTSTATUS) RtlCreateUserThread(HANDLE process, SECURITY_DESCRIPTOR *descriptor, BOOLEAN suspended, ULONG zero_bits, SIZE_T reserve, SIZE_T commit,
	void *routine, void *parameter, HANDLE *thread, CLIENT_ID *client)
{
	SECURITY_ATTRIBUTES security = {sizeof security, descriptor, FALSE};
	HANDLE handle;
	DWORD id = 0;
	const NTSTATUS status = start(&handle, process, &security, routine, parameter, suspended, reserve, &id);
	if (!NT_SUCCESS(status))
		return status;
	if (client)
		*client = (CLIENT_ID){(HANDLE)(ULONG_PTR)GetProcessId(process), (HANDLE)(ULONG_PTR)id};
	if (thread)
		*thread = handle;
	else
		CloseHandle(handle);
	return status;
}

NATIVE(NTSTATUS) NtCreateThreadEx(HANDLE *thread, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attributes, HANDLE process, void *routine, void *parameter,
	ULONG flags, SIZE_T zero_bits, SIZE_T commit, SIZE_T reserve, attribute_list *list)
{
	SECURITY_ATTRIBUTES security = {sizeof security, attributes ? attributes->SecurityDescriptor : NULL, attributes && (attributes->Attributes & 2)};
	DWORD id = 0;
	const NTSTATUS status = start(thread, process, &security, routine, parameter, (flags & CREATED_SUSPENDED) != 0, reserve, &id);
	const SIZE_T count = list ? (list->length - offsetof(attribute_list, items)) / sizeof list->items[0] : 0;
	for (SIZE_T index = 0; NT_SUCCESS(status) && index < count; ++index)
		if (list->items[index].kind == ATTRIBUTE_CLIENT_ID && list->items[index].size >= sizeof(CLIENT_ID)) {
			*(CLIENT_ID *)list->items[index].value = (CLIENT_ID){(HANDLE)(ULONG_PTR)GetProcessId(process), (HANDLE)(ULONG_PTR)id};
			if (list->items[index].answered)
				*list->items[index].answered = sizeof(CLIENT_ID);
		}
	return status;
}

NATIVE(void) RtlExitUserThread(ULONG status)
{
	ExitThread(status);
}

static NTSTATUS counted(DWORD before, ULONG *count)
{
	if (before == (DWORD)-1)
		return last_status();
	if (count)
		*count = before;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtSuspendThread(HANDLE thread, ULONG *count) { return counted(SuspendThread(thread), count); }
NATIVE(NTSTATUS) NtResumeThread(HANDLE thread, ULONG *count) { return counted(ResumeThread(thread), count); }
NATIVE(NTSTATUS) NtAlertResumeThread(HANDLE thread, ULONG *count) { return counted(ResumeThread(thread), count); }
NATIVE(NTSTATUS) NtGetContextThread(HANDLE thread, CONTEXT *context) { return done(GetThreadContext(thread, context)); }
NATIVE(NTSTATUS) NtSetContextThread(HANDLE thread, const CONTEXT *context) { return done(SetThreadContext(thread, context)); }

NATIVE(NTSTATUS) NtTerminateThread(HANDLE thread, NTSTATUS status)
{
	if (!thread || GetThreadId(thread) == GetCurrentThreadId())
		ExitThread((DWORD)status);
	return done(TerminateThread(thread, (DWORD)status));
}

/* Without a process the call ends the other threads, which the process's own end does as well. */
NATIVE(NTSTATUS) NtTerminateProcess(HANDLE process, NTSTATUS status)
{
	return process ? done(TerminateProcess(process, (UINT)status)) : STATUS_SUCCESS;
}

static NTSTATUS each_thread(HANDLE process, BOOL resume)
{
	const DWORD id = GetProcessId(process);
	THREADENTRY32 entry = {sizeof entry};
	if (!id)
		return last_status();
	const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (list == INVALID_HANDLE_VALUE)
		return last_status();
	for (BOOL more = Thread32First(list, &entry); more; more = Thread32Next(list, &entry)) {
		if (entry.th32OwnerProcessID != id || entry.th32ThreadID == GetCurrentThreadId())
			continue;
		const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
		if (!thread)
			continue;
		if (resume)
			ResumeThread(thread);
		else
			SuspendThread(thread);
		CloseHandle(thread);
	}
	CloseHandle(list);
	/* The caller's own thread stops last, with everything else done. */
	if (!resume && id == GetCurrentProcessId())
		SuspendThread(GetCurrentThread());
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtSuspendProcess(HANDLE process) { return each_thread(process, FALSE); }
NATIVE(NTSTATUS) NtResumeProcess(HANDLE process) { return each_thread(process, TRUE); }

/* The native call queued to a thread has three arguments where the Win32 one has one. */
typedef struct {
	void (NTAPI *routine)(ULONG_PTR, ULONG_PTR, ULONG_PTR);
	ULONG_PTR arguments[3];
} queued_call;

static void CALLBACK run_queued(ULONG_PTR parameter)
{
	const queued_call call = *(queued_call *)parameter;
	release((void *)parameter);
	call.routine(call.arguments[0], call.arguments[1], call.arguments[2]);
}

NATIVE(NTSTATUS) NtQueueApcThread(HANDLE thread, void (NTAPI *routine)(ULONG_PTR, ULONG_PTR, ULONG_PTR), ULONG_PTR first, ULONG_PTR second, ULONG_PTR third)
{
	if (GetProcessIdOfThread(thread) != GetCurrentProcessId())
		return GetProcessIdOfThread(thread) ? STATUS_ACCESS_DENIED : STATUS_INVALID_HANDLE;
	queued_call *call = allocate(sizeof *call);
	if (!call)
		return STATUS_NO_MEMORY;
	*call = (queued_call){routine, {first, second, third}};
	if (QueueUserAPC(run_queued, thread, (ULONG_PTR)call))
		return STATUS_SUCCESS;
	const NTSTATUS status = last_status();
	release(call);
	return status;
}

NATIVE(BOOL) RtlIsCurrentProcess(HANDLE process) { return process == GetCurrentProcess() || own(process); }
NATIVE(BOOL) RtlIsCurrentThread(HANDLE thread) { return thread == GetCurrentThread() || GetThreadId(thread) == GetCurrentThreadId(); }

NATIVE(void *) RtlGetCurrentPeb(void)
{
#ifdef _WIN64
	return (void *)__readgsqword(0x60);
#else
	return (void *)__readfsdword(0x30);
#endif
}

NATIVE(BOOLEAN) RtlIsProcessorFeaturePresent(ULONG feature) { return (BOOLEAN)IsProcessorFeaturePresent(feature); }
NATIVE(void *) RtlEncodePointer(void *pointer) { return EncodePointer(pointer); }
NATIVE(void *) RtlDecodePointer(void *pointer) { return DecodePointer(pointer); }
NATIVE(void *) RtlEncodeSystemPointer(void *pointer) { return EncodeSystemPointer(pointer); }
NATIVE(void *) RtlDecodeSystemPointer(void *pointer) { return DecodeSystemPointer(pointer); }
NATIVE(void) RtlSetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter) { SetUnhandledExceptionFilter(filter); }
NATIVE(void) NtFlushProcessWriteBuffers(void) { FlushProcessWriteBuffers(); }

/* Pages stay in memory for the calling process; the range answered is whole pages, as on Windows. */
static NTSTATUS lock_range(HANDLE process, void **address, SIZE_T *size, BOOL lock)
{
	if (!own(process))
		return STATUS_ACCESS_DENIED;
	const ULONG_PTR first = (ULONG_PTR)*address & ~(ULONG_PTR)0xfff, end = ((ULONG_PTR)*address + *size + 0xfff) & ~(ULONG_PTR)0xfff;
	*address = (void *)first;
	*size = end - first;
	return done(lock ? VirtualLock(*address, *size) : VirtualUnlock(*address, *size));
}

NATIVE(NTSTATUS) NtLockVirtualMemory(HANDLE process, void **address, SIZE_T *size, ULONG options) { return lock_range(process, address, size, TRUE); }
NATIVE(NTSTATUS) NtUnlockVirtualMemory(HANDLE process, void **address, SIZE_T *size, ULONG options) { return lock_range(process, address, size, FALSE); }

NATIVE(NTSTATUS) NtFlushVirtualMemory(HANDLE process, const void **address, SIZE_T *size, IO_STATUS_BLOCK *result)
{
	return own(process) ? done(FlushViewOfFile(*address, *size)) : STATUS_ACCESS_DENIED;
}

/* What the previous state was, then the new one: the flags of SetThreadExecutionState. */
NATIVE(NTSTATUS) NtSetThreadExecutionState(EXECUTION_STATE state, EXECUTION_STATE *before)
{
	*before = SetThreadExecutionState(state);
	return *before ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

#define PROCESS_INFORMATION_PRIORITY 18
#define PROCESS_INFORMATION_AFFINITY 21

/* The settings that have a Win32 call go through it; the others only tune how Windows schedules or reports, and are taken as they are. */
NATIVE(NTSTATUS) NtSetInformationProcess(HANDLE process, ULONG kind, void *information, ULONG size)
{
	if (kind == PROCESS_INFORMATION_AFFINITY)
		return size == sizeof(DWORD_PTR) ? done(SetProcessAffinityMask(process, *(DWORD_PTR *)information)) : STATUS_INFO_LENGTH_MISMATCH;
	if (kind == PROCESS_INFORMATION_PRIORITY) {
		static const DWORD classes[] = {0, IDLE_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS, HIGH_PRIORITY_CLASS, REALTIME_PRIORITY_CLASS,
			BELOW_NORMAL_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS};
		const BYTE wanted = size == 2 ? ((const BYTE *)information)[1] : 0;
		return size != 2 ? STATUS_INFO_LENGTH_MISMATCH : !wanted || wanted >= ARRAYSIZE(classes) ? STATUS_INVALID_PARAMETER :
			done(SetPriorityClass(process, classes[wanted]));
	}
	return GetProcessId(process) ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

#define CALL_SPECIAL 1

/* A special call interrupts its thread at once. For the calling thread that is a call; another one can't be interrupted here. */
static NTSTATUS call_special(HANDLE thread, void (NTAPI *routine)(ULONG_PTR, ULONG_PTR, ULONG_PTR), ULONG_PTR first, ULONG_PTR second, ULONG_PTR third)
{
	if (!GetThreadId(thread))
		return STATUS_INVALID_HANDLE;
	if (GetThreadId(thread) != GetCurrentThreadId())
		return STATUS_NOT_SUPPORTED;
	routine(first, second, third);
	return STATUS_SUCCESS;
}

/* The second handle is one kept for such calls, which needs none here, or 1 for a special call; 32-bit programs have no special ones. */
NATIVE(NTSTATUS) NtQueueApcThreadEx(HANDLE thread, HANDLE reserve, void (NTAPI *routine)(ULONG_PTR, ULONG_PTR, ULONG_PTR), ULONG_PTR first, ULONG_PTR second, ULONG_PTR third)
{
	if (reserve == (HANDLE)CALL_SPECIAL)
		return sizeof(void *) == 4 ? STATUS_INVALID_HANDLE : call_special(thread, routine, first, second, third);
	return NtQueueApcThread(thread, routine, first, second, third);
}

NATIVE(NTSTATUS) NtQueueApcThreadEx2(HANDLE thread, HANDLE reserve, ULONG flags, void (NTAPI *routine)(ULONG_PTR, ULONG_PTR, ULONG_PTR), ULONG_PTR first, ULONG_PTR second,
	ULONG_PTR third)
{
	if (flags & ~CALL_SPECIAL)
		return STATUS_INVALID_PARAMETER;
	if (flags & CALL_SPECIAL)
		return sizeof(void *) == 4 ? STATUS_NOT_SUPPORTED : call_special(thread, routine, first, second, third);
	return NtQueueApcThread(thread, routine, first, second, third);
}

__declspec(dllimport) NTSTATUS NTAPI NtAlertThreadByThreadId(HANDLE thread);

NATIVE(NTSTATUS) NtAlertMultipleThreadByThreadId(const HANDLE *threads, ULONG count, void *boost, void *parameters)
{
	NTSTATUS status = STATUS_SUCCESS;
	for (ULONG index = 0; index < count; ++index) {
		const NTSTATUS alerted = NtAlertThreadByThreadId(threads[index]);
		if (!NT_SUCCESS(alerted))
			status = alerted;
	}
	return status;
}

#define HANDLE_INHERITED 2

/* Threads and processes are walked by their numbers, so that a walk goes on when the one it stands at has ended. */
NATIVE(NTSTATUS) NtGetNextThread(HANDLE process, HANDLE last, ACCESS_MASK access, ULONG attributes, ULONG flags, HANDLE *next)
{
	if (flags)
		return STATUS_INVALID_PARAMETER;
	const DWORD owner = GetProcessId(process);
	DWORD id = last ? GetThreadId(last) : 0;
	if (!owner || (last && !id))
		return STATUS_INVALID_HANDLE;
	const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (all == INVALID_HANDLE_VALUE)
		return last_status();
	HANDLE found = NULL;
	for (DWORD best = 1; best && !found; id = best) {
		THREADENTRY32 entry = {sizeof entry};
		best = 0;
		for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
			if (entry.th32OwnerProcessID == owner && entry.th32ThreadID > id && (!best || entry.th32ThreadID < best))
				best = entry.th32ThreadID;
		if (best)
			found = OpenThread(access, (attributes & HANDLE_INHERITED) != 0, best);
	}
	CloseHandle(all);
	if (!found)
		return STATUS_NO_MORE_ENTRIES;
	*next = found;
	return STATUS_SUCCESS;
}

#define PREVIOUS_PROCESS 1

NATIVE(NTSTATUS) NtGetNextProcess(HANDLE last, ACCESS_MASK access, ULONG attributes, ULONG flags, HANDLE *next)
{
	const BOOL back = (flags & PREVIOUS_PROCESS) != 0;
	if (flags & ~PREVIOUS_PROCESS)
		return STATUS_INVALID_PARAMETER;
	DWORD id = last ? GetProcessId(last) : back ? MAXDWORD : 0;
	if (last && !id)
		return STATUS_INVALID_HANDLE;
	const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (all == INVALID_HANDLE_VALUE)
		return last_status();
	HANDLE found = NULL;
	for (DWORD best = 1; best && !found; id = best) {
		PROCESSENTRY32W entry = {sizeof entry};
		best = 0;
		for (BOOL more = Process32FirstW(all, &entry); more; more = Process32NextW(all, &entry)) {
			const DWORD each = entry.th32ProcessID;
			if (each && (back ? each < id && each > best : each > id && (!best || each < best)))
				best = each;
		}
		if (best)
			found = OpenProcess(access, (attributes & HANDLE_INHERITED) != 0, best);
	}
	CloseHandle(all);
	if (!found)
		return STATUS_NO_MORE_ENTRIES;
	*next = found;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) NtImpersonateAnonymousToken(HANDLE thread) { return done(ImpersonateAnonymousToken(thread)); }

/* Who called the function that asks, and who called that one. */
NATIVE(void) RtlGetCallersAddress(void **caller, void **above)
{
	void *frames[2] = {0};
	RtlCaptureStackBackTrace(2, ARRAYSIZE(frames), frames, NULL);
	*caller = frames[0];
	*above = frames[1];
}

/* The return addresses of the calls that lead here; the flags' second byte says how many to leave out. */
NATIVE(ULONG) RtlWalkFrameChain(void **callers, ULONG count, ULONG flags)
{
	return RtlCaptureStackBackTrace(1 + (flags >> 8 & 0xff), min(count, 0xffff), callers, NULL);
}

/* What the page that every process shares with the system says of it. */
static const BYTE *system_page(void) { return (const BYTE *)0x7ffe0000; }
NATIVE(const WCHAR *) RtlGetNtSystemRoot(void) { return (const WCHAR *)(system_page() + 0x30); }
NATIVE(ULONG) RtlGetActiveConsoleId(void) { return WTSGetActiveConsoleSessionId(); }
NATIVE(BOOLEAN) RtlIsStateSeparationEnabled(void) { return FALSE; }

NATIVE(ULONG) RtlGetSuiteMask(void)
{
	OSVERSIONINFOEXW version = {.dwOSVersionInfoSize = sizeof version};
	GetVersionExW((OSVERSIONINFOW *)&version);
	return version.wSuiteMask;
}

/* The process block has the answer among its flags. */
NATIVE(BOOLEAN) RtlAreLongPathsEnabled(void) { return ((const BYTE *)RtlGetCurrentPeb())[3] >> 7; }

/* The frames that a thread has marked, the last first, kept in its block. */
typedef struct marked_frame {
	ULONG flags;
	struct marked_frame *previous;
	const void *context;
} marked_frame;

static marked_frame **last_frame(void)
{
#ifdef _WIN64
	return (marked_frame **)(__readgsqword(0x30) + 0x17c0);
#else
	return (marked_frame **)(__readfsdword(0x18) + 0xfb0);
#endif
}

NATIVE(marked_frame *) RtlGetFrame(void) { return *last_frame(); }

NATIVE(void) RtlPushFrame(marked_frame *frame)
{
	frame->previous = *last_frame();
	*last_frame() = frame;
}

/* The frames marked after this one go with it. */
NATIVE(void) RtlPopFrame(marked_frame *frame)
{
	marked_frame *at = *last_frame();
	while (at && at != frame)
		at = at->previous;
	if (at)
		*last_frame() = at->previous;
}
