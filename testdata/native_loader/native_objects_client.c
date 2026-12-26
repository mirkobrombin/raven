/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Calls of ntdll on processes, threads, sections, ports of completion and stacks, and the block of parameters a process is made with. */
#include <windows.h>
#include <winternl.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "native_objects_answers.inc"
#endif

static HMODULE ntdll;

#define NATIVE(result, name, ...) \
	static result (NTAPI *name)(__VA_ARGS__); \
	if (!name && !(name = (void *)GetProcAddress(ntdll, #name))) { \
		note("%s missing\n", #name); \
		return; \
	}

/* The start of RTL_USER_PROCESS_PARAMETERS, at the program's width. */
typedef struct {
	ULONG room, length, flags, debug;
	HANDLE console;
	ULONG console_flags;
	HANDLE input, output, error;
	UNICODE_STRING folder;
	HANDLE folder_handle;
	UNICODE_STRING libraries, image, command;
	WCHAR *environment;
	ULONG x, y, width, height, columns, rows, fill, window_flags, show;
	UNICODE_STRING title, desktop, shell, runtime;
} parameters;

static void counted(const char *what, const parameters *all, const UNICODE_STRING *text)
{
	const BYTE *place = (const BYTE *)text->Buffer;
	note(" %s %d/%d %d", what, text->Length, text->MaximumLength, place != NULL);
	if (!(all->flags & 1))
		place += place ? (ULONG_PTR)all : 0;
	note(" %d [", place >= (const BYTE *)(all + 1) && place < (const BYTE *)all + all->length);
	for (int at = 0; place && at < text->Length / 2; ++at)
		note("%c", (char)((const WCHAR *)place)[at]);
	note("]");
}

static void show(const char *when, const parameters *all)
{
	note("%s: flags %x same room %d debug %x console %d environment %d\n", when, (UINT)all->flags, all->room == all->length, (UINT)all->debug, all->console != NULL, all->environment != NULL);
	counted("folder", all, &all->folder);
	counted("libraries", all, &all->libraries);
	counted("image", all, &all->image);
	counted("command", all, &all->command);
	note("\n");
	counted("title", all, &all->title);
	counted("desktop", all, &all->desktop);
	counted("shell", all, &all->shell);
	counted("runtime", all, &all->runtime);
	note("\n");
}

static void process_parameters(void)
{
	NATIVE(LONG, RtlCreateProcessParameters, parameters **, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, WCHAR *, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *)
	NATIVE(LONG, RtlCreateProcessParametersEx, parameters **, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, WCHAR *, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, ULONG)
	NATIVE(parameters *, RtlNormalizeProcessParams, parameters *)
	NATIVE(parameters *, RtlDeNormalizeProcessParams, parameters *)
	NATIVE(LONG, RtlDestroyProcessParameters, parameters *)
	NATIVE(void, RtlInitUnicodeString, UNICODE_STRING *, const WCHAR *)
	static WCHAR environment[] = L"A=1\0B=2\0";
	UNICODE_STRING image, libraries, folder, command, title, desktop, shell, runtime;
	parameters *all = (void *)7;
	RtlInitUnicodeString(&image, L"C:\\folder\\program.exe");
	RtlInitUnicodeString(&libraries, L"C:\\libraries");
	RtlInitUnicodeString(&folder, L"C:\\Windows\\");
	RtlInitUnicodeString(&command, L"program and more");
	RtlInitUnicodeString(&title, L"title");
	RtlInitUnicodeString(&desktop, L"desk");
	RtlInitUnicodeString(&shell, L"");
	RtlInitUnicodeString(&runtime, L"run");
	LONG status = RtlCreateProcessParameters(&all, &image, &libraries, &folder, &command, environment, &title, &desktop, &shell, &runtime);
	note("full %x\n", (UINT)status);
	if (status)
		return;
	show("made", all);
	const parameters *const same = RtlNormalizeProcessParams(all);
	note("normal %d\n", same == all);
	show("normal", all);
	RtlNormalizeProcessParams(all);
	RtlDeNormalizeProcessParams(all);
	show("back", all);
	RtlDeNormalizeProcessParams(all);
	note("destroyed %x\n", (UINT)RtlDestroyProcessParameters(all));
	status = RtlCreateProcessParametersEx(&all, &image, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 1);
	note("least %x\n", (UINT)status);
	note(" title %d/%d %d desktop %d/%d %d", all->title.Length, all->title.MaximumLength, all->title.Buffer != NULL, all->desktop.Length, all->desktop.MaximumLength, all->desktop.Buffer != NULL);
	note(" shell %d/%d %d runtime %d/%d %d", all->shell.Length, all->shell.MaximumLength, all->shell.Buffer != NULL, all->runtime.Length, all->runtime.MaximumLength, all->runtime.Buffer != NULL);
	note(" command %d/%d image %d/%d folder %d flags %x\n", all->command.Length, all->command.MaximumLength, all->image.Length, all->image.MaximumLength, all->folder.MaximumLength, (UINT)all->flags);
	note("destroyed %x\n", (UINT)RtlDestroyProcessParameters(all));
	status = RtlCreateProcessParametersEx(&all, &image, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 2);
	note("flags %x\n", (UINT)status);
	if (!status)
		RtlDestroyProcessParameters(all);
	note("nothing %d", RtlNormalizeProcessParams(NULL) == NULL);
	note(" %d", RtlDeNormalizeProcessParams(NULL) == NULL);
	note("\n");
}

static void completion(void)
{
	NATIVE(LONG, NtCreateIoCompletion, HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, ULONG)
	NATIVE(LONG, NtOpenIoCompletion, HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *)
	NATIVE(LONG, NtSetIoCompletion, HANDLE, ULONG_PTR, ULONG_PTR, LONG, SIZE_T)
	NATIVE(LONG, NtQueryIoCompletion, HANDLE, ULONG, void *, ULONG, ULONG *)
	NATIVE(void, RtlInitUnicodeString, UNICODE_STRING *, const WCHAR *)
	UNICODE_STRING name;
	OBJECT_ATTRIBUTES object;
	InitializeObjectAttributes(&object, &name, 0, NULL, NULL);
	WCHAR path[80];
	HANDLE first = NULL, second = NULL;
	ULONG depth = 77;
	DWORD session = 0;
	ProcessIdToSessionId(GetCurrentProcessId(), &session);
	wsprintfW(path, L"\\Sessions\\%d\\BaseNamedObjects\\RavenCompletion", (int)session);
	RtlInitUnicodeString(&name, path);
	LONG status = NtOpenIoCompletion(&second, IO_COMPLETION_ALL_ACCESS, &object);
	note("absent %x\n", (UINT)status);
	status = NtCreateIoCompletion(&first, IO_COMPLETION_ALL_ACCESS, &object, 1);
	note("made %x", (UINT)status);
	status = NtOpenIoCompletion(&second, IO_COMPLETION_ALL_ACCESS, &object);
	note(" opened %x\n", (UINT)status);
	status = NtSetIoCompletion(first, 1, 2, 3, 4);
	note("sent %x", (UINT)status);
	status = NtQueryIoCompletion(second, 0, &depth, sizeof depth, NULL);
	note(" waiting %x %d\n", (UINT)status, (int)depth);
	status = NtOpenIoCompletion(&second, IO_COMPLETION_ALL_ACCESS, NULL);
	note("nameless %x\n", (UINT)status);
	CloseHandle(first);
	CloseHandle(second);
}

static int calls;

static void NTAPI called(void *first, void *second, void *third)
{
	calls = calls * 1000 + (int)(INT_PTR)first * 100 + (int)(INT_PTR)second * 10 + (int)(INT_PTR)third;
}

static void asynchronous(void)
{
	NATIVE(LONG, NtQueueApcThreadEx, HANDLE, HANDLE, void *, void *, void *, void *)
	NATIVE(LONG, NtQueueApcThreadEx2, HANDLE, HANDLE, ULONG, void *, void *, void *, void *)
	NATIVE(LONG, NtTestAlert, void)
	NATIVE(LONG, NtAlertMultipleThreadByThreadId, HANDLE *, ULONG, void *, void *)
	NATIVE(LONG, NtWaitForAlertByThreadId, void *, LARGE_INTEGER *)
	LONG status = NtQueueApcThreadEx(GetCurrentThread(), NULL, called, (void *)1, (void *)2, (void *)3);
	note("queued %x", (UINT)status);
	const DWORD slept = SleepEx(0, TRUE);
	note(" %d %d", (int)slept, calls);
	calls = 0;
	status = NtQueueApcThreadEx2(GetCurrentThread(), NULL, 0, called, (void *)4, (void *)5, (void *)6);
	note(" %x", (UINT)status);
	status = NtTestAlert();
	note(" %x %d\n", (UINT)status, calls);
	calls = 0;
	/* A special call comes at once, without a wait that can be alerted. */
	status = NtQueueApcThreadEx(GetCurrentThread(), (HANDLE)1, called, (void *)1, (void *)1, (void *)1);
	Sleep(0);
	note("special %x", (UINT)status);
	note(" %d", calls);
	calls = 0;
	status = NtQueueApcThreadEx2(GetCurrentThread(), NULL, 1, called, (void *)2, (void *)2, (void *)2);
	Sleep(0);
	note(" %x", (UINT)status);
	note(" %d\n", calls);
	status = NtQueueApcThreadEx2(GetCurrentThread(), NULL, 0x80, called, NULL, NULL, NULL);
	note("flags %x", (UINT)status);
	status = NtQueueApcThreadEx((HANDLE)0x1230, NULL, called, NULL, NULL, NULL);
	note(" handle %x\n", (UINT)status);
	HANDLE threads[2] = {(HANDLE)(ULONG_PTR)GetCurrentThreadId(), (HANDLE)(ULONG_PTR)GetCurrentThreadId()};
	LARGE_INTEGER none = {.QuadPart = 0};
	status = NtAlertMultipleThreadByThreadId(threads, 1, NULL, NULL);
	note("alerted %x", (UINT)status);
	status = NtWaitForAlertByThreadId(NULL, &none);
	note(" %x", (UINT)status);
	status = NtWaitForAlertByThreadId(NULL, &none);
	note(" %x", (UINT)status);
	status = NtAlertMultipleThreadByThreadId(threads, 0, NULL, NULL);
	note(" none %x", (UINT)status);
	threads[0] = (HANDLE)0x7ffffff0;
	status = NtAlertMultipleThreadByThreadId(threads, 1, NULL, NULL);
	note(" unknown %x\n", (UINT)status);
}

static DWORD WINAPI wait_a_while(void *event) { return WaitForSingleObject(event, 10000); }

static void walking(void)
{
	NATIVE(LONG, NtGetNextProcess, HANDLE, ACCESS_MASK, ULONG, ULONG, HANDLE *)
	NATIVE(LONG, NtGetNextThread, HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, HANDLE *)
	HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL), other = CreateThread(NULL, 0, wait_a_while, event, 0, NULL), last = NULL, next = NULL;
	int count = 0, own = 0, current = 0;
	LONG status;
	while (!(status = NtGetNextThread(GetCurrentProcess(), last, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &next)) && ++count < 1000) {
		own += GetThreadId(next) == GetThreadId(other);
		current += GetThreadId(next) == GetCurrentThreadId();
		if (last)
			CloseHandle(last);
		last = next;
	}
	note("threads %d %d %d end %x\n", count >= 2, own, current, (UINT)status);
	CloseHandle(last);
	last = NULL;
	count = own = 0;
	while (!(status = NtGetNextProcess(last, PROCESS_QUERY_LIMITED_INFORMATION, 0, 0, &next)) && ++count < 5000) {
		own += GetProcessId(next) == GetCurrentProcessId();
		if (last)
			CloseHandle(last);
		last = next;
	}
	note("processes %d %d end %x\n", count >= 1, own, (UINT)status);
	if (last)
		CloseHandle(last);
	status = NtGetNextProcess(NULL, PROCESS_QUERY_LIMITED_INFORMATION, 0, 8, &next);
	note("flags %x", (UINT)status);
	status = NtGetNextThread(GetCurrentProcess(), NULL, THREAD_QUERY_LIMITED_INFORMATION, 0, 8, &next);
	note(" %x", (UINT)status);
	status = NtGetNextThread((HANDLE)0x1230, NULL, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &next);
	note(" handle %x\n", (UINT)status);
	SetEvent(event);
	WaitForSingleObject(other, INFINITE);
	CloseHandle(other);
	CloseHandle(event);
}

static void mapped(void)
{
	NATIVE(LONG, NtAreMappedFilesTheSame, void *, void *)
	WCHAR folder[MAX_PATH], path[2][MAX_PATH];
	void *views[4] = {0};
	GetTempPathW(MAX_PATH, folder);
	HANDLE files[2], sections[3];
	for (int at = 0; at < 2; ++at) {
		DWORD done;
		GetTempFileNameW(folder, L"rvn", 0, path[at]);
		files[at] = CreateFileW(path[at], GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
		WriteFile(files[at], "text", 4, &done, NULL);
		sections[at] = CreateFileMappingW(files[at], NULL, PAGE_READONLY, 0, 0, NULL);
		views[at] = MapViewOfFile(sections[at], FILE_MAP_READ, 0, 0, 0);
	}
	views[2] = MapViewOfFile(sections[0], FILE_MAP_READ, 0, 0, 0);
	sections[2] = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x1000, NULL);
	views[3] = MapViewOfFile(sections[2], FILE_MAP_READ, 0, 0, 0);
	static const int pairs[][2] = {{0, 0}, {0, 2}, {0, 1}, {0, 3}, {3, 3}};
	for (int at = 0; at < ARRAYSIZE(pairs); ++at)
		{
			note("mapped %d", pairs[at][0]);
			note(" %d", pairs[at][1]);
			note(" %x", (UINT)NtAreMappedFilesTheSame(views[pairs[at][0]], views[pairs[at][1]]));
			note("\n");
		}
	void *const own = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), *const kernel = GetModuleHandleW(L"kernel32.dll");
	LONG status = NtAreMappedFilesTheSame(own, own);
	note("memory %x", (UINT)status);
	status = NtAreMappedFilesTheSame(kernel, ntdll);
	note(" images %x", (UINT)status);
	status = NtAreMappedFilesTheSame(kernel, kernel);
	note(" %x", (UINT)status);
	status = NtAreMappedFilesTheSame(NULL, kernel);
	note(" nothing %x\n", (UINT)status);
	for (int at = 0; at < 4; ++at)
		UnmapViewOfFile(views[at]);
	for (int at = 0; at < 3; ++at)
		CloseHandle(sections[at]);
	CloseHandle(files[0]);
	CloseHandle(files[1]);
}

typedef struct {
	void *old_base, *old_limit, *base, *limit, *reserved;
} stack_place;

static void stacks(void)
{
	NATIVE(LONG, RtlCreateUserStack, SIZE_T, SIZE_T, ULONG_PTR, SIZE_T, SIZE_T, stack_place *)
	NATIVE(void, RtlFreeUserStack, void *)
	static const SIZE_T sizes[][4] = {{0x11000, 0x110000, 1, 1}, {0x11000, 0x110000, 0x10000, 0x10000}, {0, 0, 1, 1}, {0x20000, 0x10000, 1, 1}, {0x1000, 0x100000, 0x10000, 0x10000}, {0, 0x200000, 0x1000, 0x10000}, {0x4000, 0x80000, 0x3000, 0x10000},
		{0x4000, 0x80000, 0x1000, 0x30000}};
	for (int at = 0; at < ARRAYSIZE(sizes); ++at) {
		stack_place place = {0};
		const LONG status = RtlCreateUserStack(sizes[at][0], sizes[at][1], 0, sizes[at][2], sizes[at][3], &place);
		note("stack %x %x %x %x: %x", (UINT)sizes[at][0], (UINT)sizes[at][1], (UINT)sizes[at][2], (UINT)sizes[at][3], (UINT)status);
		if (!status) {
			MEMORY_BASIC_INFORMATION guard = {0}, top = {0};
			VirtualQuery((char *)place.limit - 1, &guard, sizeof guard);
			VirtualQuery(place.limit, &top, sizeof top);
			note(" old %d %d reserved %x committed %x", place.old_base != NULL, place.old_limit != NULL, (UINT)((char *)place.base - (char *)place.reserved), (UINT)((char *)place.base - (char *)place.limit));
			note(" guard %x %x top %x %x", (UINT)guard.State, (UINT)guard.Protect, (UINT)top.State, (UINT)top.Protect);
			RtlFreeUserStack(place.reserved);
			VirtualQuery(place.reserved, &top, sizeof top);
			note(" freed %d", top.State == MEM_FREE);
		}
		note("\n");
	}
}

static void __attribute__((noinline)) ask_callers(void **caller, void **above)
{
	NATIVE(void, RtlGetCallersAddress, void **, void **)
	RtlGetCallersAddress(caller, above);
}

static void small(void)
{
	NATIVE(LONG, NtAllocateUuids, LARGE_INTEGER *, ULONG *, ULONG *, UCHAR *)
	NATIVE(LONG, NtFlushWriteBuffer, void)
	NATIVE(LONG, NtMakeTemporaryObject, HANDLE)
	NATIVE(LONG, NtMakePermanentObject, HANDLE)
	NATIVE(LONG, NtSetEventBoostPriority, HANDLE)
	NATIVE(LONG, NtDisplayString, UNICODE_STRING *)
	NATIVE(LONG, NtImpersonateAnonymousToken, HANDLE)
	NATIVE(LONG, NtGetWriteWatch, HANDLE, ULONG, void *, SIZE_T, void **, ULONG_PTR *, ULONG *)
	NATIVE(LONG, NtResetWriteWatch, HANDLE, void *, SIZE_T)
	NATIVE(LONG, NtConvertBetweenAuxiliaryCounterAndPerformanceCounter, BOOLEAN, ULONG64 *, ULONG64 *, ULONG64 *)
	NATIVE(LONG, NtQueryAuxiliaryCounterFrequency, ULONG64 *)
	LARGE_INTEGER time;
	ULONG range = 0, sequence = 0;
	UCHAR seed[6];
	(void)NtDisplayString;
	LONG status = NtAllocateUuids(&time, &range, &sequence, seed);
	note("identifiers %x %d\n", (UINT)status, range != 0);
	status = NtFlushWriteBuffer();
	note("flushed %x\n", (UINT)status);
	HANDLE automatic = CreateEventW(NULL, FALSE, FALSE, NULL), manual = CreateEventW(NULL, TRUE, FALSE, NULL), nothing = CreateSemaphoreW(NULL, 0, 1, NULL);
	status = NtSetEventBoostPriority(automatic);
	note("boost %x", (UINT)status);
	note(" %d", (int)WaitForSingleObject(automatic, 0));
	status = NtSetEventBoostPriority(manual);
	note(" %x", (UINT)status);
	status = NtSetEventBoostPriority(nothing);
	note(" %x\n", (UINT)status);
	status = NtMakeTemporaryObject(automatic);
	note("temporary %x", (UINT)status);
	status = NtMakeTemporaryObject((HANDLE)0x1230);
	note(" %x", (UINT)status);
	status = NtMakePermanentObject((HANDLE)0x1230);
	note(" permanent %x\n", (UINT)status);
	status = NtImpersonateAnonymousToken(GetCurrentThread());
	HANDLE token = NULL;
	const BOOL opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
	note("anonymous %x %d", (UINT)status, opened);
	RevertToSelf();
	if (opened)
		CloseHandle(token);
	status = NtImpersonateAnonymousToken((HANDLE)0x1230);
	note(" %x\n", (UINT)status);
	BYTE *const watched = VirtualAlloc(NULL, 0x4000, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE), *const plain = VirtualAlloc(NULL, 0x4000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	void *pages[8];
	ULONG_PTR count = 8;
	ULONG size = 0;
	watched[0x1000] = 1;
	status = NtGetWriteWatch(GetCurrentProcess(), 0, watched, 0x4000, pages, &count, &size);
	note("watch %x %d %x\n", (UINT)status, count >= 1, (UINT)size);
	count = 8;
	status = NtGetWriteWatch(GetCurrentProcess(), 0, plain, 0x4000, pages, &count, &size);
	note("plain %x", (UINT)status);
	count = 0;
	status = NtGetWriteWatch(GetCurrentProcess(), 0, watched, 0x4000, pages, &count, &size);
	note(" none %x", (UINT)status);
	count = 8;
	status = NtGetWriteWatch(GetCurrentProcess(), 2, watched, 0x4000, pages, &count, &size);
	note(" flags %x", (UINT)status);
	status = NtGetWriteWatch(GetCurrentProcess(), 0, watched, 0, pages, &count, &size);
	note(" empty %x", (UINT)status);
	status = NtResetWriteWatch(GetCurrentProcess(), watched, 0x4000);
	note(" reset %x", (UINT)status);
	status = NtResetWriteWatch(GetCurrentProcess(), plain, 0x4000);
	note(" %x\n", (UINT)status);
	ULONG64 from = 5, to = 7, error = 9, frequency = 11;
	status = NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(FALSE, &from, &to, &error);
	note("counter %x", (UINT)status);
	status = NtQueryAuxiliaryCounterFrequency(&frequency);
	note(" %x\n", (UINT)status);
	void *caller = NULL, *above = NULL;
	ask_callers(&caller, &above);
	note("callers %d\n", caller != NULL);
}

static LONG WINAPI unused(void *context) { return context != NULL; }

static void CALLBACK expired(TP_CALLBACK_INSTANCE *instance, void *context, TP_TIMER *timer)
{
	(void)instance;
	(void)timer;
	SetEvent(context);
}

static void pools(void)
{
	NATIVE(BOOL, TpSetTimerEx, TP_TIMER *, LARGE_INTEGER *, LONG, LONG)
	NATIVE(LONG, TpSetPoolStackInformation, TP_POOL *, TP_POOL_STACK_INFORMATION *)
	NATIVE(LONG, TpQueryPoolStackInformation, TP_POOL *, TP_POOL_STACK_INFORMATION *)
	(void)unused;
	TP_POOL *const pool = CreateThreadpool(NULL);
	TP_POOL_STACK_INFORMATION sizes = {7, 7};
	LONG status = TpQueryPoolStackInformation(pool, &sizes);
	note("stack %x %x %x", (UINT)status, (UINT)sizes.StackReserve, (UINT)sizes.StackCommit);
	sizes.StackReserve = 0x80000;
	sizes.StackCommit = 0x4000;
	status = TpSetPoolStackInformation(pool, &sizes);
	note(" %x", (UINT)status);
	sizes.StackReserve = 1;
	status = TpQueryPoolStackInformation(pool, &sizes);
	note(" %x %x %x\n", (UINT)status, (UINT)sizes.StackReserve, (UINT)sizes.StackCommit);
	CloseThreadpool(pool);
	HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
	TP_TIMER *const timer = CreateThreadpoolTimer(expired, event, NULL);
	LARGE_INTEGER due = {.QuadPart = -10000000ll * 100};
	const BOOL first = TpSetTimerEx(timer, &due, 0, 0), second = TpSetTimerEx(timer, &due, 0, 0), third = TpSetTimerEx(timer, NULL, 0, 0), fourth = TpSetTimerEx(timer, NULL, 0, 0);
	note("timer %d %d %d %d", first & 0xff, second & 0xff, third & 0xff, fourth & 0xff);
	due.QuadPart = -1;
	TpSetTimerEx(timer, &due, 0, 0);
	note(" %d\n", (int)WaitForSingleObject(event, 5000));
	CloseThreadpoolTimer(timer);
	CloseHandle(event);
}

void raven_entry(void)
{
	static void (*const parts[])(void) = {process_parameters, completion, asynchronous, walking, mapped, stacks, small, pools};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	ntdll = GetModuleHandleW(L"ntdll.dll");
	for (int at = 0; at < ARRAYSIZE(parts); ++at)
		parts[at]();
	measured_end();
}
