/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The first Task Scheduler: a task is a file of the folder Tasks, in the format that [MS-TSCH] 2.4 describes, and an object of this library while a program looks at it.
 * Nothing watches the clock; a task runs when a program has it run. */
#ifndef RAVEN_MSTASK_H
#define RAVEN_MSTASK_H

#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <objbase.h>
#include <prsht.h>
#include <mstask.h>
#include <stddef.h>

#define NO_TIME ((INT64)-1)
#define MINUTES_IN_DAY 1440

enum { TEXT_APPLICATION, TEXT_PARAMETERS, TEXT_FOLDER, TEXT_CREATOR, TEXT_COMMENT, TEXTS };

typedef struct task {
	ITask ITask_iface;
	IPersistFile IPersistFile_iface;
	IProvideTaskPage IProvideTaskPage_iface;
	LONG held;
	WCHAR path[MAX_PATH];
	BOOL changed;
	GUID id;
	/* The strings in their order in the file. */
	WCHAR *texts[TEXTS];
	WCHAR *account;
	WORD data_size;
	BYTE *data;
	WORD retries, retry_interval, idle_wait, idle_deadline;
	DWORD priority, longest, exit_code, flags, task_flags;
	HRESULT status;
	SYSTEMTIME last_run;
	WORD trigger_count;
	TASK_TRIGGER *triggers;
} task;

/* job.c: a task and its file. */
HRESULT read_task(task *into, const WCHAR *path);
HRESULT write_task(task *from, const WCHAR *path, BOOL replace);
HRESULT delete_task(const WCHAR *path);
/* What a task is told to be once it is saved or read. */
void find_status(task *self);
HRESULT run_task(task *self);
HRESULT end_task(task *self);

/* when.c: minutes since 1601 in local time, and the first of a trigger that is not before a time, or NO_TIME. */
INT64 minutes_of(const SYSTEMTIME *time);
void time_of(INT64 minutes, SYSTEMTIME *out);
BOOL is_date(WORD year, WORD month, WORD day);
/* Whether there is a day at all on which its type starts it. */
BOOL has_days(const TASK_TRIGGER *of);
INT64 next_of(const TASK_TRIGGER *of, INT64 from);
HRESULT describe_trigger(const TASK_TRIGGER *of, WCHAR **out);

/* task.c: the objects. */
extern const GUID task_class, scheduler_class;
HRESULT make_task(const WCHAR *path, task **out);
HRESULT make_scheduler(REFIID iid, void **out);
HRESULT copy_text(const WCHAR *from, WCHAR **out);
WCHAR *keep_text(const WCHAR *from);
void clear_task(task *self);

static inline void *memory(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static inline void forget(void *gone) { HeapFree(GetProcessHeap(), 0, gone); }

#endif
