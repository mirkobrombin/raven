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

static void show_faces(void)
{
	static const GUID *const faces[] = {&IID_IUnknown, &IID_ITask, &IID_IScheduledWorkItem, &IID_IPersist, &IID_IPersistFile, &IID_IPersistStream, &IID_IProvideTaskPage, &IID_ITaskTrigger, &IID_ITaskScheduler};
	ITask *const task = new_task(NAME);
	ITask *loose = NULL;
	IUnknown *face;
	HRESULT status;
	for (int at = 0; at < ARRAYSIZE(faces); ++at) {
		face = NULL;
		status = ITask_QueryInterface(task, faces[at], (void **)&face);
		note("face %d %08lx\n", at, status);
		if (face)
			IUnknown_Release(face);
	}
	ITask_Release(task);
	status = CoCreateInstance(&task_id, NULL, CLSCTX_INPROC_SERVER, &IID_ITask, (void **)&loose);
	note("made alone %08lx\n", status);
	if (loose) {
		IPersistFile *file;
		WCHAR *path = NULL;
		ITask_QueryInterface(loose, &IID_IPersistFile, (void **)&file);
		status = IPersistFile_GetCurFile(file, &path);
		show_text(" its file", status, &path);
		status = IPersistFile_Save(file, NULL, FALSE);
		note(" saved %08lx\n", status);
		IPersistFile_Release(file);
		ITask_Release(loose);
	}
}

static void show_values(void)
{
	static const DWORD priorities[] = {NORMAL_PRIORITY_CLASS, IDLE_PRIORITY_CLASS, HIGH_PRIORITY_CLASS, REALTIME_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, 0, 3};
	static const WCHAR *const programs[] = {L"notepad", L"notepad.exe", L"C:\\Windows\\System32\\notepad.exe", L"NOTEPAD.EXE", L"no such program.exe", L"\"C:\\Windows\\System32\\notepad.exe\"", L""};
	static BYTE data[] = {1, 2, 3, 4, 5};
	ITask *const task = new_task(NAME);
	WCHAR *text = NULL;
	WORD first = 77, second = 77;
	DWORD value = 77;
	HRESULT status, inner = 0;
	SYSTEMTIME time;
	BYTE *kept = NULL;
	status = ITask_GetApplicationName(task, &text);
	show_text("application", status, &text);
	status = ITask_GetParameters(task, &text);
	show_text("parameters", status, &text);
	status = ITask_GetWorkingDirectory(task, &text);
	show_text("folder", status, &text);
	status = ITask_GetComment(task, &text);
	show_text("comment", status, &text);
	status = ITask_GetCreator(task, &text);
	note("creator %08lx\n", status);
	status = ITask_GetAccountInformation(task, &text);
	note("account %08lx\n", status);
	status = ITask_GetIdleWait(task, &first, &second);
	note("idle %08lx %u %u\n", status, first, second);
	status = ITask_GetErrorRetryCount(task, &first);
	note("retries %08lx\n", status);
	status = ITask_SetErrorRetryCount(task, 3);
	note("set retries %08lx\n", status);
	status = ITask_GetErrorRetryInterval(task, &first);
	note("retry interval %08lx\n", status);
	status = ITask_SetErrorRetryInterval(task, 3);
	note("set retry interval %08lx\n", status);
	status = ITask_GetPriority(task, &value);
	note("priority %08lx %lx\n", status, value);
	status = ITask_GetFlags(task, &value);
	note("flags %08lx %lx\n", status, value);
	status = ITask_GetTaskFlags(task, &value);
	note("task flags %08lx %lx\n", status, value);
	status = ITask_GetMaxRunTime(task, &value);
	note("longest %08lx %lu\n", status, value);
	status = ITask_GetExitCode(task, &value);
	note("exit %08lx %lx\n", status, value);
	status = ITask_GetStatus(task, &inner);
	note("status %08lx %08lx\n", status, inner);
	memset(&time, 0x11, sizeof time);
	status = ITask_GetMostRecentRunTime(task, &time);
	show_time("last", status, &time);
	memset(&time, 0x11, sizeof time);
	status = ITask_GetNextRunTime(task, &time);
	show_time("next", status, &time);
	status = ITask_Run(task);
	note("run %08lx\n", status);
	status = ITask_Terminate(task);
	note("terminate %08lx\n", status);
	for (int at = 0; at < ARRAYSIZE(priorities); ++at) {
		status = ITask_SetPriority(task, priorities[at]);
		value = 77;
		ITask_GetPriority(task, &value);
		note("priority %lx: %08lx %lx\n", priorities[at], status, value);
	}
	for (int at = 0; at < ARRAYSIZE(programs); ++at) {
		status = ITask_SetApplicationName(task, programs[at]);
		note("program %d %08lx\n", at, status);
		status = ITask_GetApplicationName(task, &text);
		show_text(" is", status, &text);
	}
	status = ITask_SetParameters(task, L"/a \"b c\"");
	note("set parameters %08lx\n", status);
	status = ITask_GetParameters(task, &text);
	show_text(" is", status, &text);
	status = ITask_SetWorkingDirectory(task, L"C:\\no such folder");
	note("set folder %08lx\n", status);
	status = ITask_GetWorkingDirectory(task, &text);
	show_text(" is", status, &text);
	status = ITask_SetComment(task, L"some words");
	note("set comment %08lx\n", status);
	status = ITask_GetComment(task, &text);
	show_text(" is", status, &text);
	status = ITask_SetCreator(task, L"somebody");
	note("set creator %08lx\n", status);
	status = ITask_GetCreator(task, &text);
	show_text(" is", status, &text);
	status = ITask_SetIdleWait(task, 7, 9);
	first = second = 77;
	ITask_GetIdleWait(task, &first, &second);
	note("set idle %08lx %u %u\n", status, first, second);
	status = ITask_SetFlags(task, 0xffffffff);
	ITask_GetFlags(task, &value);
	note("set flags %08lx %lx\n", status, value);
	memset(&time, 0x11, sizeof time);
	status = ITask_GetNextRunTime(task, &time);
	show_time("next", status, &time);
	inner = 0;
	ITask_GetStatus(task, &inner);
	note("status %08lx\n", inner);
	status = ITask_SetTaskFlags(task, 0xffffffff);
	ITask_GetTaskFlags(task, &value);
	note("set task flags %08lx %lx\n", status, value);
	status = ITask_SetMaxRunTime(task, 5);
	ITask_GetMaxRunTime(task, &value);
	note("set longest %08lx %lu\n", status, value);
	status = ITask_SetWorkItemData(task, sizeof data, NULL);
	note("data %08lx\n", status);
	status = ITask_SetWorkItemData(task, 0, data);
	note("data %08lx\n", status);
	status = ITask_SetWorkItemData(task, sizeof data, data);
	note("data %08lx\n", status);
	status = ITask_GetWorkItemData(task, &first, &kept);
	note("data %08lx %u %d\n", status, first, kept ? kept[4] : -1);
	CoTaskMemFree(kept);
	status = ITask_SetAccountInformation(task, L"", NULL);
	note("system account %08lx\n", status);
	status = ITask_GetAccountInformation(task, &text);
	note("account %08lx\n", status);
	ITask_Release(task);
}

typedef struct tried {
	TASK_TRIGGER_TYPE type;
	WORD year, month, day, hour, minute;
	DWORD duration, interval, flags;
	/* The two or three values of the type, in the order of its structure. */
	DWORD first, second, third;
	WORD end_year, end_month, end_day;
} tried;

static const tried triggers[] = {
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 60, 15},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 61, 15},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 23, 50, 60, 20},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 0, 0, TASK_TRIGGER_FLAG_DISABLED},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 0, 0, TASK_TRIGGER_FLAG_HAS_END_DATE, 0, 0, 0, 2030, 5, 6},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 0, 0, TASK_TRIGGER_FLAG_HAS_END_DATE, 0, 0, 0, 2030, 5, 5},
	{TASK_TIME_TRIGGER_DAILY, 2030, 5, 6, 7, 8, 0, 0, 0, 1},
	{TASK_TIME_TRIGGER_DAILY, 2030, 5, 6, 7, 8, 0, 0, 0, 3},
	{TASK_TIME_TRIGGER_DAILY, 2030, 5, 6, 7, 8, 0, 0, 0, 0},
	{TASK_TIME_TRIGGER_DAILY, 2030, 5, 6, 7, 8, 1440, 480, 0, 2},
	{TASK_TIME_TRIGGER_DAILY, 2030, 5, 6, 7, 8, 1500, 480, 0, 1},
	{TASK_TIME_TRIGGER_DAILY, 2030, 5, 6, 7, 8, 0, 0, TASK_TRIGGER_FLAG_HAS_END_DATE, 1, 0, 0, 2030, 5, 8},
	{TASK_TIME_TRIGGER_WEEKLY, 2030, 5, 6, 7, 8, 0, 0, 0, 1, TASK_MONDAY | TASK_FRIDAY},
	{TASK_TIME_TRIGGER_WEEKLY, 2030, 5, 8, 7, 8, 0, 0, 0, 2, TASK_MONDAY | TASK_FRIDAY},
	{TASK_TIME_TRIGGER_WEEKLY, 2030, 5, 8, 7, 8, 0, 0, 0, 2, TASK_SUNDAY | TASK_SATURDAY},
	{TASK_TIME_TRIGGER_WEEKLY, 2030, 5, 6, 7, 8, 0, 0, 0, 1, 0},
	{TASK_TIME_TRIGGER_WEEKLY, 2030, 5, 6, 7, 8, 0, 0, 0, 0, TASK_MONDAY},
	{TASK_TIME_TRIGGER_WEEKLY, 2030, 5, 6, 7, 8, 0, 0, 0, 1, 0xffff},
	{TASK_TIME_TRIGGER_MONTHLYDATE, 2030, 5, 6, 7, 8, 0, 0, 0, 1 | 1 << 14 | 1u << 30, 0xfff},
	{TASK_TIME_TRIGGER_MONTHLYDATE, 2030, 5, 6, 7, 8, 0, 0, 0, 1 << 4, TASK_FEBRUARY | TASK_JUNE},
	{TASK_TIME_TRIGGER_MONTHLYDATE, 2030, 5, 6, 7, 8, 0, 0, 0, 1 << 29, TASK_FEBRUARY},
	{TASK_TIME_TRIGGER_MONTHLYDATE, 2030, 5, 6, 7, 8, 0, 0, 0, 0, 0xfff},
	{TASK_TIME_TRIGGER_MONTHLYDATE, 2030, 5, 6, 7, 8, 0, 0, 0, 1, 0},
	{TASK_TIME_TRIGGER_MONTHLYDOW, 2030, 5, 6, 7, 8, 0, 0, 0, TASK_SECOND_WEEK, TASK_TUESDAY, 0xfff},
	{TASK_TIME_TRIGGER_MONTHLYDOW, 2030, 5, 6, 7, 8, 0, 0, 0, TASK_LAST_WEEK, TASK_FRIDAY | TASK_SUNDAY, TASK_MAY | TASK_JULY},
	{TASK_TIME_TRIGGER_MONTHLYDOW, 2030, 5, 6, 7, 8, 0, 0, 0, 0, TASK_FRIDAY, 0xfff},
	{TASK_TIME_TRIGGER_MONTHLYDOW, 2030, 5, 6, 7, 8, 0, 0, 0, 6, TASK_FRIDAY, 0xfff},
	{TASK_EVENT_TRIGGER_ON_IDLE, 2030, 5, 6, 7, 8},
	{TASK_EVENT_TRIGGER_AT_SYSTEMSTART, 2030, 5, 6, 7, 8},
	{TASK_EVENT_TRIGGER_AT_LOGON, 2030, 5, 6, 7, 8},
	{8, 2030, 5, 6, 7, 8},
	{TASK_TIME_TRIGGER_ONCE, 2030, 2, 29, 7, 8},
	{TASK_TIME_TRIGGER_ONCE, 1600, 2, 1, 7, 8},
	{TASK_TIME_TRIGGER_ONCE, 2030, 2, 1, 24, 8},
	{TASK_TIME_TRIGGER_ONCE, 2030, 2, 1, 7, 60},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 5, 5},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 5, 0},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 0, 5},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 10, 5, TASK_TRIGGER_FLAG_KILL_AT_DURATION_END},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 0, 0, TASK_TRIGGER_FLAG_KILL_AT_DURATION_END},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 0, 0, 0xfff0},
	{TASK_TIME_TRIGGER_ONCE, 2030, 5, 6, 7, 8, 0, 0, TASK_TRIGGER_FLAG_HAS_END_DATE, 0, 0, 0, 2030, 13, 1},
};

static void fill(TASK_TRIGGER *to, const tried *from)
{
	memset(to, 0, sizeof *to);
	to->cbTriggerSize = sizeof *to;
	to->wBeginYear = from->year;
	to->wBeginMonth = from->month;
	to->wBeginDay = from->day;
	to->wEndYear = from->end_year;
	to->wEndMonth = from->end_month;
	to->wEndDay = from->end_day;
	to->wStartHour = from->hour;
	to->wStartMinute = from->minute;
	to->MinutesDuration = from->duration;
	to->MinutesInterval = from->interval;
	to->rgFlags = from->flags;
	to->TriggerType = from->type;
	if (from->type == TASK_TIME_TRIGGER_MONTHLYDATE) {
		to->Type.MonthlyDate.rgfDays = from->first;
		to->Type.MonthlyDate.rgfMonths = (WORD)from->second;
	} else {
		to->Type.MonthlyDOW.wWhichWeek = (WORD)from->first;
		to->Type.MonthlyDOW.rgfDaysOfTheWeek = (WORD)from->second;
		to->Type.MonthlyDOW.rgfMonths = (WORD)from->third;
	}
}

static void show_trigger(const char *what, HRESULT status, const TASK_TRIGGER *its)
{
	const WORD *const type = (const WORD *)&its->Type;
	note("%s %08lx %u %u-%u-%u to %u-%u-%u %u:%u %lu/%lu %lx %d %04x %04x %04x %u %u\n", what, status, its->cbTriggerSize, its->wBeginYear, its->wBeginMonth, its->wBeginDay, its->wEndYear, its->wEndMonth,
		its->wEndDay, its->wStartHour, its->wStartMinute, its->MinutesDuration, its->MinutesInterval, its->rgFlags, its->TriggerType, type[0], type[1], type[2], its->Reserved2, its->wRandomMinutesInterval);
}

/* The times from the first of May 2030 at noon to the end of 2031, eight at most, and those of two days that begin in the middle of a run. */
static void show_times(ITask *task)
{
	SYSTEMTIME begin = {.wYear = 2030, .wMonth = 5, .wDay = 1, .wHour = 12}, end = {.wYear = 2032, .wMonth = 1, .wDay = 1}, *times = NULL;
	WORD count = 8;
	HRESULT status = ITask_GetRunTimes(task, &begin, &end, &count, &times);
	note(" times %08lx %u\n", status, count);
	for (int at = 0; at < count && times; ++at)
		show_time("  at", 0, times + at);
	CoTaskMemFree(times);
	begin.wDay = 6;
	begin.wHour = 7;
	begin.wMinute = 8;
	begin.wSecond = 1;
	end = begin;
	end.wDay = 8;
	end.wSecond = 0;
	times = NULL;
	count = 4;
	status = ITask_GetRunTimes(task, &begin, &end, &count, &times);
	note(" close times %08lx %u\n", status, count);
	for (int at = 0; at < count && times; ++at)
		show_time("  at", 0, times + at);
	CoTaskMemFree(times);
}

static void show_triggers(void)
{
	TASK_TRIGGER its;
	WCHAR *text = NULL;
	for (int at = 0; at < ARRAYSIZE(triggers); ++at) {
		ITask *const task = new_task(NAME);
		ITaskTrigger *trigger = NULL;
		WORD index = 77;
		HRESULT status = ITask_CreateTrigger(task, &index, &trigger);
		if (!trigger) {
			note("trigger %d %08lx\n", at, status);
			ITask_Release(task);
			continue;
		}
		fill(&its, triggers + at);
		status = ITaskTrigger_SetTrigger(trigger, &its);
		note("trigger %d %08lx\n", at, status);
		if (SUCCEEDED(status)) {
			memset(&its, 0x11, sizeof its);
			its.cbTriggerSize = sizeof its;
			status = ITaskTrigger_GetTrigger(trigger, &its);
			show_trigger(" is", status, &its);
			status = ITaskTrigger_GetTriggerString(trigger, &text);
			show_text(" says", status, &text);
			show_times(task);
		}
		ITaskTrigger_Release(trigger);
		ITask_Release(task);
	}
}

static void show_many(void)
{
	ITask *const task = new_task(NAME);
	ITaskTrigger *held[3], *other = NULL;
	TASK_TRIGGER its;
	SYSTEMTIME now;
	WORD index, count;
	ULONG left;
	WCHAR *text = NULL;
	HRESULT status = ITask_GetTriggerCount(task, &count);
	note("count %08lx %u\n", status, count);
	for (int at = 0; at < 3; ++at) {
		status = ITask_CreateTrigger(task, &index, held + at);
		note("create %08lx %u\n", status, index);
	}
	GetLocalTime(&now);
	status = ITaskTrigger_GetTrigger(held[0], &its);
	note("new one %08lx %d %d %lx %d %u %u %lu %lu\n", status, its.wBeginYear == now.wYear, its.wEndYear, its.rgFlags, its.TriggerType, its.Type.Daily.DaysInterval, its.cbTriggerSize, its.MinutesDuration,
		its.MinutesInterval);
	for (int at = 0; at < 3; ++at) {
		fill(&its, triggers + 7 + at * 6);
		its.wStartHour = (WORD)(10 + at);
		status = ITaskTrigger_SetTrigger(held[at], &its);
		note("set %08lx\n", status);
	}
	show_times(task);
	status = ITask_DeleteTrigger(task, 1);
	note("delete %08lx\n", status);
	status = ITask_DeleteTrigger(task, 2);
	note("delete %08lx\n", status);
	ITask_GetTriggerCount(task, &count);
	note("count %u\n", count);
	for (int at = 0; at < 3; ++at) {
		memset(&its, 0x11, sizeof its);
		status = ITaskTrigger_GetTrigger(held[at], &its);
		note("get %d %08lx %u\n", at, status, its.wStartHour);
	}
	status = ITaskTrigger_SetTrigger(held[1], &its);
	note("set the one gone %08lx\n", status);
	status = ITaskTrigger_GetTriggerString(held[1], &text);
	note("text of the one gone %08lx\n", status);
	status = ITask_GetTrigger(task, 1, &other);
	note("the second %08lx %d\n", status, other == held[2]);
	if (other)
		ITaskTrigger_Release(other);
	status = ITask_GetTrigger(task, 2, &other);
	note("the third %08lx\n", status);
	status = ITask_GetTriggerString(task, 1, &text);
	show_text("text", status, &text);
	status = ITask_GetTriggerString(task, 2, &text);
	note("text %08lx\n", status);
	status = ITaskTrigger_SetTrigger(held[0], NULL);
	note("nothing %08lx\n", status);
	status = ITaskTrigger_GetTrigger(held[0], NULL);
	note("nothing %08lx\n", status);
	its.cbTriggerSize = sizeof its - 1;
	status = ITaskTrigger_SetTrigger(held[0], &its);
	note("size %08lx\n", status);
	its.cbTriggerSize = 0;
	status = ITaskTrigger_GetTrigger(held[0], &its);
	note("size %08lx %u\n", status, its.cbTriggerSize);
	for (int at = 0; at < 3; ++at) {
		left = ITaskTrigger_Release(held[at]);
		note("left %lu\n", left);
	}
	left = ITask_Release(task);
	note("left %lu\n", left);
}

static BYTE bytes[4096];

static void show_file(const WCHAR *path)
{
	DWORD size = 0;
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		note("no file %lu\n", GetLastError());
		return;
	}
	ReadFile(file, bytes, sizeof bytes, &size, NULL);
	CloseHandle(file);
	note("file of %lu\n", size);
	/* The version of Windows and the task's own identifier are never the same. */
	memset(bytes, 0, 2);
	memset(bytes + 4, 0, 16);
	for (DWORD at = 0; at < size; at += 16) {
		note("%04lx", at);
		for (DWORD each = at; each < at + 16 && each < size; ++each)
			note(" %02x", bytes[each]);
		note("\n");
	}
}

static void show_files(void)
{
	static BYTE data[] = {1, 2, 3, 4, 5};
	ITask *task = new_task(NAME);
	IPersistFile *file;
	ITaskTrigger *trigger;
	TASK_TRIGGER its;
	WCHAR *path = NULL, *text = NULL;
	WORD index, count = 0;
	DWORD value;
	CLSID clsid;
	HRESULT inner = 0, status;
	ITaskScheduler_Delete(scheduler, NAME);
	ITaskScheduler_Delete(scheduler, L"raven other");
	ITask_QueryInterface(task, &IID_IPersistFile, (void **)&file);
	status = IPersistFile_IsDirty(file);
	note("changed %08lx\n", status);
	status = IPersistFile_GetClassID(file, &clsid);
	note("class %08lx %d\n", status, IsEqualGUID(&clsid, &task_id));
	status = IPersistFile_GetCurFile(file, &path);
	note("file %08lx [%ls]\n", status, path);
	status = IPersistFile_Load(file, path, STGM_READ);
	note("load %08lx\n", status);
	ITask_SetApplicationName(task, L"C:\\Windows\\System32\\cmd.exe");
	ITask_SetParameters(task, L"/c exit 7");
	ITask_SetWorkingDirectory(task, L"C:\\Windows");
	ITask_SetComment(task, L"words");
	ITask_SetCreator(task, L"maker");
	ITask_SetWorkItemData(task, sizeof data, data);
	ITask_SetFlags(task, TASK_FLAG_INTERACTIVE | TASK_FLAG_RUN_ONLY_IF_LOGGED_ON);
	for (int at = 0; at < 2; ++at) {
		ITask_CreateTrigger(task, &index, &trigger);
		fill(&its, triggers + (at ? 19 : 1));
		ITaskTrigger_SetTrigger(trigger, &its);
		ITaskTrigger_Release(trigger);
	}
	status = IPersistFile_IsDirty(file);
	note("changed %08lx\n", status);
	status = IPersistFile_Save(file, NULL, TRUE);
	note("save %08lx\n", status);
	show_file(path);
	status = IPersistFile_IsDirty(file);
	note("changed %08lx\n", status);
	status = IPersistFile_Save(file, path, FALSE);
	note("save %08lx\n", status);
	status = IPersistFile_Save(file, path, TRUE);
	note("save %08lx\n", status);
	status = ITaskScheduler_AddWorkItem(scheduler, NAME, (IScheduledWorkItem *)task);
	note("add %08lx\n", status);
	status = ITaskScheduler_AddWorkItem(scheduler, L"raven other", (IScheduledWorkItem *)task);
	note("add %08lx\n", status);
	CoTaskMemFree(path);
	path = NULL;
	status = IPersistFile_GetCurFile(file, &path);
	show_text("file", status, &path);
	IPersistFile_Release(file);
	ITask_GetStatus(task, &inner);
	note("status %08lx\n", inner);
	ITask_Release(task);
	task = NULL;
	status = ITaskScheduler_Activate(scheduler, NAME, &IID_ITask, (IUnknown **)&task);
	note("activate %08lx\n", status);
	if (task) {
		status = ITask_GetApplicationName(task, &text);
		show_text("application", status, &text);
		status = ITask_GetParameters(task, &text);
		show_text("parameters", status, &text);
		status = ITask_GetWorkingDirectory(task, &text);
		show_text("folder", status, &text);
		status = ITask_GetComment(task, &text);
		show_text("comment", status, &text);
		status = ITask_GetCreator(task, &text);
		show_text("creator", status, &text);
		status = ITask_GetFlags(task, &value);
		note("flags %08lx %lx\n", status, value);
		ITask_GetTriggerCount(task, &count);
		note("count %u\n", count);
		show_times(task);
		ITask_Release(task);
	}
	status = ITaskScheduler_IsOfType(scheduler, NAME, &IID_ITask);
	note("type %08lx\n", status);
	status = ITaskScheduler_IsOfType(scheduler, NAME, &IID_IPersistStream);
	note("type %08lx\n", status);
}

static void show_list(void)
{
	IEnumWorkItems *all = NULL, *copy = NULL;
	WCHAR **names = NULL;
	ULONG fetched = 77, found = 0;
	HRESULT status = ITaskScheduler_Enum(scheduler, NULL);
	note("list %08lx\n", status);
	status = ITaskScheduler_Enum(scheduler, &all);
	note("list %08lx\n", status);
	status = IEnumWorkItems_Next(all, 0, &names, &fetched);
	note("next %08lx %lu\n", status, fetched);
	status = IEnumWorkItems_Next(all, 2, &names, NULL);
	note("next %08lx\n", status);
	while (SUCCEEDED(IEnumWorkItems_Next(all, 1, &names, &fetched)) && fetched) {
		if (!lstrcmpiW(names[0], L"raven task.job") || !lstrcmpiW(names[0], L"raven other.job"))
			++found;
		CoTaskMemFree(names[0]);
		CoTaskMemFree(names);
	}
	note("found %lu\n", found);
	status = IEnumWorkItems_Next(all, 1, &names, &fetched);
	note("next %08lx %d %lu\n", status, !!names, fetched);
	status = IEnumWorkItems_Skip(all, 1);
	note("skip %08lx\n", status);
	status = IEnumWorkItems_Clone(all, &copy);
	note("clone %08lx\n", status);
	if (copy) {
		status = IEnumWorkItems_Skip(copy, 1);
		note("skip %08lx\n", status);
		IEnumWorkItems_Release(copy);
	}
	status = IEnumWorkItems_Reset(all);
	note("reset %08lx\n", status);
	status = IEnumWorkItems_Skip(all, 1);
	note("skip %08lx\n", status);
	IEnumWorkItems_Release(all);
}

/* Whoever wants to know how a task goes looks at it again. */
static void show_run(void)
{
	ITask *task = NULL;
	SYSTEMTIME time;
	DWORD value = 0;
	HRESULT inner = 0, status = ITaskScheduler_Activate(scheduler, NAME, &IID_ITask, (IUnknown **)&task);
	status = ITask_Run(task);
	note("run %08lx\n", status);
	ITask_GetStatus(task, &inner);
	note("status %08lx\n", inner);
	ITask_Release(task);
	for (int at = 0; at < 100; ++at) {
		ITaskScheduler_Activate(scheduler, NAME, &IID_ITask, (IUnknown **)&task);
		status = ITask_GetExitCode(task, &value);
		ITask_GetStatus(task, &inner);
		ITask_GetMostRecentRunTime(task, &time);
		ITask_Release(task);
		if (value == 7 && inner != SCHED_S_TASK_RUNNING)
			break;
		Sleep(100);
	}
#ifndef SHOW_LINES
	/* The machine that the answers are from had nobody logged on to run it for. */
	if (value != 7)
		say("FAIL the task did not run\n", 26);
#endif
	note("exit %08lx %lx\n", status, value);
	note("then %08lx %d\n", inner, time.wYear > 2000);
	status = ITaskScheduler_Delete(scheduler, NAME);
	note("delete %08lx\n", status);
	status = ITaskScheduler_Delete(scheduler, L"raven other");
	note("delete %08lx\n", status);
	status = ITaskScheduler_Delete(scheduler, NAME);
	note("delete %08lx\n", status);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	const HRESULT status = CoCreateInstance(&scheduler_id, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskScheduler, (void **)&scheduler);
	note("scheduler %08lx\n", status);
	if (scheduler) {
		show_names();
		show_faces();
		show_values();
		show_triggers();
		show_many();
		show_files();
		show_list();
		show_run();
		ITaskScheduler_Release(scheduler);
	}
	measured_end();
}
