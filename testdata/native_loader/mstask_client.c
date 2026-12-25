/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The first Task Scheduler: what tasks and triggers begin with, which values they take, when they run, how they say so, their files, and a task that runs. */
#define COBJMACROS
#define CINTERFACE
#define INITGUID
#include <windows.h>
#include <objbase.h>
#include <mstask.h>
#ifndef SHOW_LINES
#include "mstask_answers.inc"
#endif
#include "measured_lines.h"

#define NAME L"raven task"

static const GUID scheduler_id = {0x148bd52a, 0xa2ab, 0x11ce, {0xb1, 0x1f, 0x00, 0xaa, 0x00, 0x53, 0x05, 0x03}}, task_id = {0x148bd520, 0xa2ab, 0x11ce, {0xb1, 0x1f, 0x00, 0xaa, 0x00, 0x53, 0x05, 0x03}};
static ITaskScheduler *scheduler;

static ITask *new_task(const WCHAR *name)
{
	ITask *task = NULL;
	ITaskScheduler_NewWorkItem(scheduler, name, &task_id, &IID_ITask, (IUnknown **)&task);
	return task;
}

/* The text a call gave, and lets go of it. */
static void show_text(const char *what, HRESULT status, WCHAR **text)
{
	if (SUCCEEDED(status) && *text) {
		note("%s %08lx [%ls]\n", what, status, *text);
		CoTaskMemFree(*text);
	} else
		note("%s %08lx\n", what, status);
	*text = NULL;
}

static void show_time(const char *what, HRESULT status, const SYSTEMTIME *time)
{
	note("%s %08lx %u-%u-%u (%u) %u:%u:%u.%u\n", what, status, time->wYear, time->wMonth, time->wDay, time->wDayOfWeek, time->wHour, time->wMinute, time->wSecond, time->wMilliseconds);
}

static void show_names(void)
{
	static const WCHAR *const names[] = {L"plain", L"with space", L"named.job", L"named.ext", L"two.dots.job", L"", L"in\\folder", L"in/folder", L"c:colon", L"star*", L"what?", L"dot.", L".job", L"NAMED.JOB"};
	ITask *task;
	IPersistFile *file;
	WCHAR *path = NULL;
	HRESULT status;
	for (int at = 0; at < ARRAYSIZE(names); ++at) {
		task = NULL;
		status = ITaskScheduler_NewWorkItem(scheduler, names[at], &task_id, &IID_ITask, (IUnknown **)&task);
		note("name %d %08lx %d\n", at, status, !!task);
		if (!task)
			continue;
		ITask_QueryInterface(task, &IID_IPersistFile, (void **)&file);
		status = IPersistFile_GetCurFile(file, &path);
		show_text(" its file", status, &path);
		IPersistFile_Release(file);
		ITask_Release(task);
	}
	status = ITaskScheduler_Delete(scheduler, L"nobody has this");
	note("delete %08lx\n", status);
	status = ITaskScheduler_Delete(scheduler, L"nobody.has");
	note("delete %08lx\n", status);
	status = ITaskScheduler_Activate(scheduler, L"nobody has this", &IID_ITask, (IUnknown **)&task);
	note("activate %08lx\n", status);
	status = ITaskScheduler_IsOfType(scheduler, L"nobody has this", &IID_ITask);
	note("type %08lx\n", status);
	status = ITaskScheduler_NewWorkItem(scheduler, NAME, &IID_ITask, &IID_ITask, (IUnknown **)&task);
	note("class %08lx\n", status);
	status = ITaskScheduler_NewWorkItem(scheduler, NAME, &task_id, &IID_IPersistStream, (IUnknown **)&task);
	note("interface %08lx\n", status);
	status = ITaskScheduler_SetTargetComputer(scheduler, NULL);
	note("computer %08lx\n", status);
}
