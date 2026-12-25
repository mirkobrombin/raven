/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"
#include <psapi.h>
#include <tlhelp32.h>

/* Dumps of a process, as debuggers and crash reporters read them: a list of streams, each a table of threads, modules or pieces of
 * memory that say where in the file the rest of them is. */

/* "MDMP" as the bytes of the file have it. */
#undef MINIDUMP_SIGNATURE
#define MINIDUMP_SIGNATURE 0x504d444d

/* What the headers for programs leave out of the thread's record. */
typedef struct thread_basics {
	NTSTATUS status;
	void *teb;
	CLIENT_ID id;
	ULONG_PTR affinity;
	LONG priority, base_priority;
} thread_basics;

NTSYSAPI NTSTATUS NTAPI RtlGetVersion(RTL_OSVERSIONINFOW *version);

typedef struct dump {
	HANDLE process, file;
	DWORD id, type;
	const MINIDUMP_CALLBACK_INFORMATION *callback;
	/* Whether the program writes the dump itself, given each piece. */
	BOOL by_program, failed;
	HRESULT status;
	ULONG64 at;
	MINIDUMP_DIRECTORY streams[64];
	DWORD stream_count;
	table threads, modules, memory;
	DWORD writer;
	const CONTEXT *own;
} dump;

/* A thread and what it runs with, kept until the lists are written. */
typedef struct thread {
	MINIDUMP_THREAD out;
	HANDLE handle;
	CONTEXT context;
} thread;

static BOOL ask(dump *to, ULONG kind, MINIDUMP_CALLBACK_INPUT *in, MINIDUMP_CALLBACK_OUTPUT *out)
{
	if (!to->callback || !to->callback->CallbackRoutine)
		return FALSE;
	in->ProcessId = to->id;
	in->ProcessHandle = to->process;
	in->CallbackType = kind;
	return to->callback->CallbackRoutine(to->callback->CallbackParam, in, out);
}

static void write_at(dump *to, ULONG64 at, const void *bytes, DWORD size)
{
	DWORD done = 0;
	if (to->failed || !size)
		return;
	if (to->by_program) {
		/* The offset, the bytes and their number stand where the input's other members do. */
		struct {
			ULONG id;
			HANDLE process;
			ULONG kind;
			struct {
				HANDLE file;
				ULONG64 offset;
				const void *bytes;
				ULONG size;
			} io;
		} __attribute__((packed, aligned(4))) in = {to->id, to->process, IoWriteAllCallback, {to->file, at, bytes, size}};
		MINIDUMP_CALLBACK_INPUT whole = {0};
		MINIDUMP_CALLBACK_OUTPUT out = {.Status = S_OK};
		memcpy(&whole, &in, sizeof in);
		to->failed = !to->callback->CallbackRoutine(to->callback->CallbackParam, &whole, &out) || FAILED(out.Status);
		if (to->failed)
			SetLastError(FAILED(out.Status) ? (DWORD)out.Status : ERROR_WRITE_FAULT);
		return;
	}
	LARGE_INTEGER place = {.QuadPart = (LONGLONG)at};
	to->failed = !SetFilePointerEx(to->file, place, NULL, FILE_BEGIN) || !WriteFile(to->file, bytes, size, &done, NULL) || done != size;
}
