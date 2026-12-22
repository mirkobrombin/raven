/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: calls that arrived with later systems or are kept for old ones: file completions of the thread pool, classic
 * event tracing, private atom tables, languages, and memory with extended parameters. */
#include "ntdll_private.h"
#include <wmistr.h>
#include <evntrace.h>

typedef void (NTAPI *io_routine)(TP_CALLBACK_INSTANCE *instance, void *context, void *overlapped, IO_STATUS_BLOCK *result, TP_IO *io);

typedef struct {
	io_routine routine;
	void *context;
	TP_IO *io;
} io_callback;

/* The pool of kernel32 gives an error and a count where this one gives the block the kernel wrote. */
static void CALLBACK io_finished(TP_CALLBACK_INSTANCE *instance, void *context, void *overlapped, ULONG error, ULONG_PTR bytes, TP_IO *io)
{
	const io_callback *callback = context;
	IO_STATUS_BLOCK result = {.Status = error ? status_of(error) : STATUS_SUCCESS, .Information = bytes};
	callback->routine(instance, callback->context, overlapped, &result, io);
}

NATIVE(NTSTATUS) TpAllocIoCompletion(TP_IO **io, HANDLE file, io_routine routine, void *context, TP_CALLBACK_ENVIRON *environment)
{
	io_callback *callback = allocate(sizeof *callback);
	if (!callback)
		return STATUS_NO_MEMORY;
	*callback = (io_callback){routine, context, NULL};
	/* The record lives as long as the process: a completion may still be on its way when the object is released. */
	*io = CreateThreadpoolIo(file, io_finished, callback, environment);
	const NTSTATUS status = done(*io != NULL);
	if (!NT_SUCCESS(status))
		release(callback);
	return status;
}

NATIVE(void) TpStartAsyncIoOperation(TP_IO *io) { StartThreadpoolIo(io); }
NATIVE(void) TpCancelAsyncIoOperation(TP_IO *io) { CancelThreadpoolIo(io); }
NATIVE(void) TpWaitForIoCompletion(TP_IO *io, BOOL cancel) { WaitForThreadpoolIoCallbacks(io, cancel); }
NATIVE(void) TpReleaseIoCompletion(TP_IO *io) { CloseThreadpoolIo(io); }

NATIVE(NTSTATUS) RtlSetIoCompletionCallback(HANDLE file, LPOVERLAPPED_COMPLETION_ROUTINE routine, ULONG flags)
{
	return done(BindIoCompletionCallback(file, routine, flags));
}

NATIVE(ULONG) EtwRegisterTraceGuidsW(WMIDPREQUEST request, void *context, const GUID *control, ULONG count, TRACE_GUID_REGISTRATION *classes,
	const WCHAR *image, const WCHAR *resource, TRACEHANDLE *handle)
{
	return RegisterTraceGuidsW(request, context, control, count, classes, image, resource, handle);
}

/* The image and the resource only say where the events' description is, which no session here asks for. */
NATIVE(ULONG) RegisterTraceGuidsA(WMIDPREQUEST request, void *context, const GUID *control, ULONG count, TRACE_GUID_REGISTRATION *classes,
	const char *image, const char *resource, TRACEHANDLE *handle)
{
	return RegisterTraceGuidsW(request, context, control, count, classes, NULL, NULL, handle);
}

NATIVE(ULONG) EtwRegisterTraceGuidsA(WMIDPREQUEST request, void *context, const GUID *control, ULONG count, TRACE_GUID_REGISTRATION *classes,
	const char *image, const char *resource, TRACEHANDLE *handle)
{
	return RegisterTraceGuidsA(request, context, control, count, classes, image, resource, handle);
}

NATIVE(ULONG) EtwUnregisterTraceGuids(TRACEHANDLE handle) { return UnregisterTraceGuids(handle); }
NATIVE(ULONG) EtwGetTraceEnableFlags(TRACEHANDLE handle) { return GetTraceEnableFlags(handle); }
NATIVE(UCHAR) EtwGetTraceEnableLevel(TRACEHANDLE handle) { return GetTraceEnableLevel(handle); }
NATIVE(TRACEHANDLE) EtwGetTraceLoggerHandle(void *buffer) { return GetTraceLoggerHandle(buffer); }
NATIVE(ULONG) EtwLogTraceEvent(TRACEHANDLE session, EVENT_TRACE_HEADER *event) { return TraceEvent(session, event); }

/* No session collects messages, so writing one succeeds and reaches nobody. */
NATIVE(ULONG) EtwTraceMessageVa(TRACEHANDLE session, ULONG flags, const GUID *message, USHORT number, va_list arguments)
{
	return ERROR_SUCCESS;
}

NATIVE_C(ULONG) EtwTraceMessage(TRACEHANDLE session, ULONG flags, const GUID *message, USHORT number, ...)
{
	return ERROR_SUCCESS;
}

/* No program takes part in Windows' quality reports. */
NATIVE(BOOL) WinSqmIsOptedIn(void) { return FALSE; }
NATIVE(void) WinSqmStartSession(void *session, ULONG identifier, ULONG flags) {}
NATIVE(void) WinSqmEndSession(HANDLE session) {}
NATIVE(void) WinSqmIncrementDWORD(HANDLE session, ULONG identifier, ULONG value) {}
NATIVE(void) WinSqmSetDWORD(HANDLE session, ULONG identifier, ULONG value) {}
NATIVE(void) WinSqmSetIfMaxDWORD(HANDLE session, ULONG identifier, ULONG value) {}

#define FIRST_ATOM 0xc000
#define PINNED 0x80000000U
