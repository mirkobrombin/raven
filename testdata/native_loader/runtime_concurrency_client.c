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
