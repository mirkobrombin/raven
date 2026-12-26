// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The Concurrency Runtime while it was part of the C runtime: what programs of Visual C++ 2010, 2012 and 2013 ask msvcr100.dll, msvcr110.dll
// and msvcr120.dll for. Each line says what a call answered, and runtime_concurrency_answers.inc holds Windows' own.

#include <windows.h>

#include "measured_lines.h"
#ifndef SHOW_LINES
#include "runtime_concurrency_answers.inc"
#endif

#ifdef _WIN64
#define MEMBER
#define NAME(wide, narrow) wide
#else
#define MEMBER __attribute__((thiscall))
#define NAME(wide, narrow) narrow
#endif

typedef void *(MEMBER *Made)(void *);
typedef void(MEMBER *Done)(void *);
typedef BOOLEAN(MEMBER *Asked)(void *);
typedef BOOLEAN(MEMBER *AskedFor)(void *, unsigned);
typedef size_t(MEMBER *Waited)(void *, unsigned);
typedef void *(MEMBER *Watched)(void *, void(__cdecl *)(void *), void *, int);
typedef void(MEMBER *Given)(void *, void *);
typedef void *(MEMBER *Told)(void *, const char *);

static HMODULE library;

static void *found(const char *name)
{
	return (void *)GetProcAddress(library, name);
}

static void locks(void)
{
	static ULONG_PTR lock[32], readers[32], event[32];
	const Made make = found(NAME("??0critical_section@Concurrency@@QEAA@XZ", "??0critical_section@Concurrency@@QAE@XZ"));
	const Done enter = found(NAME("?lock@critical_section@Concurrency@@QEAAXXZ", "?lock@critical_section@Concurrency@@QAEXXZ"));
	const Asked try = found(NAME("?try_lock@critical_section@Concurrency@@QEAA_NXZ", "?try_lock@critical_section@Concurrency@@QAE_NXZ"));
	const AskedFor try_for = found(NAME("?try_lock_for@critical_section@Concurrency@@QEAA_NI@Z", "?try_lock_for@critical_section@Concurrency@@QAE_NI@Z"));
	const Done leave = found(NAME("?unlock@critical_section@Concurrency@@QEAAXXZ", "?unlock@critical_section@Concurrency@@QAEXXZ"));
	const Done end = found(NAME("??1critical_section@Concurrency@@QEAA@XZ", "??1critical_section@Concurrency@@QAE@XZ"));
	note("lock made %d", make(lock) == lock);
	note(" try %d", try(lock));
	leave(lock);
	enter(lock);
	leave(lock);
	note(" timed %d", try_for ? try_for(lock, 10) : -1);
	if (try_for)
		leave(lock);
	end(lock);
	note("\n");
	const Made make_readers = found(NAME("??0reader_writer_lock@Concurrency@@QEAA@XZ", "??0reader_writer_lock@Concurrency@@QAE@XZ"));
	const Asked try_read = found(NAME("?try_lock_read@reader_writer_lock@Concurrency@@QEAA_NXZ", "?try_lock_read@reader_writer_lock@Concurrency@@QAE_NXZ"));
	const Asked try_write = found(NAME("?try_lock@reader_writer_lock@Concurrency@@QEAA_NXZ", "?try_lock@reader_writer_lock@Concurrency@@QAE_NXZ"));
	const Done leave_readers = found(NAME("?unlock@reader_writer_lock@Concurrency@@QEAAXXZ", "?unlock@reader_writer_lock@Concurrency@@QAEXXZ"));
	const Done end_readers = found(NAME("??1reader_writer_lock@Concurrency@@QEAA@XZ", "??1reader_writer_lock@Concurrency@@QAE@XZ"));
	make_readers(readers);
	note("readers %d", try_read(readers));
	note(" writer beside %d", try_write(readers));
	leave_readers(readers);
	note(" writer %d", try_write(readers));
	leave_readers(readers);
	end_readers(readers);
	note("\n");
	const Made make_event = found(NAME("??0event@Concurrency@@QEAA@XZ", "??0event@Concurrency@@QAE@XZ"));
	const Waited wait = found(NAME("?wait@event@Concurrency@@QEAA_KI@Z", "?wait@event@Concurrency@@QAEII@Z"));
	const Done set = found(NAME("?set@event@Concurrency@@QEAAXXZ", "?set@event@Concurrency@@QAEXXZ"));
	const Done reset = found(NAME("?reset@event@Concurrency@@QEAAXXZ", "?reset@event@Concurrency@@QAEXXZ"));
	const Done end_event = found(NAME("??1event@Concurrency@@QEAA@XZ", "??1event@Concurrency@@QAE@XZ"));
	make_event(event);
	note("event %d", (int)wait(event, 0));
	set(event);
	note(" set %d", (int)wait(event, 50));
	reset(event);
	note(" reset %d", (int)wait(event, 5));
	end_event(event);
	note("\n");
}

static void memory(void)
{
	void *(__cdecl *const take)(size_t) = found(NAME("?Alloc@Concurrency@@YAPEAX_K@Z", "?Alloc@Concurrency@@YAPAXI@Z"));
	void(__cdecl *const give)(void *) = found(NAME("?Free@Concurrency@@YAXPEAX@Z", "?Free@Concurrency@@YAXPAX@Z"));
	unsigned(__cdecl *const context)(void) = found("?Id@Context@Concurrency@@SAIXZ");
	unsigned(__cdecl *const processors)(void) = found("?GetProcessorCount@Concurrency@@YAIXZ");
	BYTE *const block = take(100);
	SYSTEM_INFO system;
	GetSystemInfo(&system);
	FillMemory(block, 100, 7);
	give(block);
	note("block %d", block != NULL);
	note(" context %x", context());
	note(" processors %d", processors() == system.dwNumberOfProcessors);
	note("\n");
}

static void texts(const char *title, const char *made, const char *plain)
{
	const Told with = found(made);
	const Made without = found(plain);
	const char *object[8] = {0};
	note("%s", title);
	if (!with || !without) {
		note(" none\n");
		return;
	}
	with(object, "why");
	note(" table %d text %s", object[0] != NULL, object[1] ? object[1] : "none");
	ZeroMemory(object, sizeof(object));
	without(object);
	note(" plain %s\n", object[1] ? object[1] : "none");
}

static int called;

static void __cdecl stopped(void *data)
{
	called += *(int *)data;
}

static void tokens(void)
{
	void *(__cdecl *const make)(void) = found(NAME("?_NewTokenState@_CancellationTokenState@details@Concurrency@@SAPEAV123@XZ",
		"?_NewTokenState@_CancellationTokenState@details@Concurrency@@SAPAV123@XZ"));
	const Done cancel = found(NAME("?_Cancel@_CancellationTokenState@details@Concurrency@@QEAAXXZ", "?_Cancel@_CancellationTokenState@details@Concurrency@@QAEXXZ"));
	const Watched watch = found(NAME("?_RegisterCallback@_CancellationTokenState@details@Concurrency@@QEAAPEAV_CancellationTokenRegistration@23@P6AXPEAX@Z0H@Z",
		"?_RegisterCallback@_CancellationTokenState@details@Concurrency@@QAEPAV_CancellationTokenRegistration@23@P6AXPAX@Z0H@Z"));
	const Given remove = found(NAME("?_DeregisterCallback@_CancellationTokenState@details@Concurrency@@QEAAXPEAV_CancellationTokenRegistration@23@@Z",
		"?_DeregisterCallback@_CancellationTokenState@details@Concurrency@@QAEXPAV_CancellationTokenRegistration@23@@Z"));
	if (!make || !cancel || !watch || !remove) {
		note("tokens: none\n");
		return;
	}
	static int one = 1, ten = 10, hundred = 100;
	void *const state = make();
	void *const first = watch(state, stopped, &one, 0), *const second = watch(state, stopped, &ten, 0);
	note("tokens: made %d watched %d %d", state != NULL, first != NULL, second != NULL);
	remove(state, second);
	note(" before %d", called);
	cancel(state);
	note(" cancelled %d", called);
	cancel(state);
	note(" again %d", called);
	watch(state, stopped, &hundred, 0);
	note(" late %d\n", called);
	called = 0;
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	static const WCHAR *const names[] = {L"msvcr100.dll", L"msvcr110.dll", L"msvcr120.dll"};
	for (int at = 0; at < ARRAYSIZE(names); ++at) {
		library = LoadLibraryW(names[at]);
		note("library %d: %d\n", at, library != NULL);
		if (!library)
			continue;
		locks();
		memory();
		texts("invalid_operation", NAME("??0invalid_operation@Concurrency@@QEAA@PEBD@Z", "??0invalid_operation@Concurrency@@QAE@PBD@Z"),
			NAME("??0invalid_operation@Concurrency@@QEAA@XZ", "??0invalid_operation@Concurrency@@QAE@XZ"));
		texts("task_canceled", NAME("??0task_canceled@Concurrency@@QEAA@PEBD@Z", "??0task_canceled@Concurrency@@QAE@PBD@Z"),
			NAME("??0task_canceled@Concurrency@@QEAA@XZ", "??0task_canceled@Concurrency@@QAE@XZ"));
		tokens();
	}
	measured_end();
}
