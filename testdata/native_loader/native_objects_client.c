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
