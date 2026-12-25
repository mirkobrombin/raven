/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The scheduler, a task, its triggers and the list of all tasks, as programs hold them. The object of a trigger knows it by its number, so that taking one away moves the later ones up. */
#include "mstask.h"

#define IDLE_WAIT 10
#define IDLE_DEADLINE 60
#define THREE_DAYS 259200000
#define KNOWN_FLAGS 0x7fff
#define MOST_LISTED TASK_MAX_RUN_TIMES
/* The first year that a FILETIME can tell. */
#define FIRST_YEAR 1601

typedef struct trigger {
	ITaskTrigger ITaskTrigger_iface;
	LONG held;
	task *of;
	WORD at;
} trigger;

typedef struct scheduler {
	ITaskScheduler ITaskScheduler_iface;
	LONG held;
	WCHAR computer[MAX_COMPUTERNAME_LENGTH + 3];
} scheduler;

typedef struct task_list {
	IEnumWorkItems IEnumWorkItems_iface;
	LONG held;
	HANDLE found;
	BOOL ended;
	WIN32_FIND_DATAW next;
	ULONG passed;
} task_list;

static HRESULT list_from(ULONG passed, IEnumWorkItems **out);

HRESULT copy_text(const WCHAR *from, WCHAR **out)
{
	const SIZE_T size = (lstrlenW(from) + 1) * sizeof *from;
	if (!(*out = CoTaskMemAlloc(size)))
		return E_OUTOFMEMORY;
	memcpy(*out, from, size);
	return S_OK;
}

WCHAR *keep_text(const WCHAR *from)
{
	const SIZE_T size = (lstrlenW(from) + 1) * sizeof *from;
	WCHAR *const kept = memory(size);
	if (kept)
		memcpy(kept, from, size);
	return kept;
}

void clear_task(task *self)
{
	for (int at = 0; at < TEXTS; ++at) {
		forget(self->texts[at]);
		self->texts[at] = NULL;
	}
	forget(self->account);
	forget(self->data);
	forget(self->triggers);
	self->account = NULL;
	self->data = NULL;
	self->triggers = NULL;
	self->data_size = self->trigger_count = 0;
}

/* ---- a trigger ---- */

static trigger *trigger_of(ITaskTrigger *face) { return CONTAINING_RECORD(face, trigger, ITaskTrigger_iface); }

static HRESULT WINAPI trigger_query(ITaskTrigger *face, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_ITaskTrigger) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	ITaskTrigger_AddRef(face);
	return S_OK;
}

static ULONG WINAPI trigger_add(ITaskTrigger *face) { return InterlockedIncrement(&trigger_of(face)->held); }

static ULONG WINAPI trigger_release(ITaskTrigger *face)
{
	trigger *const self = trigger_of(face);
	const ULONG left = InterlockedDecrement(&self->held);
	if (left)
		return left;
	ITask_Release(&self->of->ITask_iface);
	forget(self);
	return 0;
}

static BOOL is_time_trigger(TASK_TRIGGER_TYPE type) { return type <= TASK_TIME_TRIGGER_MONTHLYDOW; }

static HRESULT WINAPI trigger_set(ITaskTrigger *face, const PTASK_TRIGGER given)
{
	trigger *const self = trigger_of(face);
	if (!given || given->cbTriggerSize != sizeof *given || !is_date(given->wBeginYear, given->wBeginMonth, given->wBeginDay) || !has_days(given))
		return E_INVALIDARG;
	if (given->rgFlags & TASK_TRIGGER_FLAG_HAS_END_DATE && !is_date(given->wEndYear, given->wEndMonth, given->wEndDay))
		return E_INVALIDARG;
	if (given->wStartHour > 23 || given->wStartMinute > 59 || given->TriggerType > TASK_EVENT_TRIGGER_AT_LOGON)
		return E_INVALIDARG;
	if (given->MinutesInterval && given->MinutesDuration <= given->MinutesInterval)
		return E_INVALIDARG;
	if (self->at >= self->of->trigger_count)
		return E_FAIL;
	TASK_TRIGGER *const kept = self->of->triggers + self->at;
	*kept = *given;
	kept->rgFlags &= KNOWN_FLAGS;
	kept->Reserved1 = kept->Reserved2 = kept->wRandomMinutesInterval = 0;
	if (!is_time_trigger(given->TriggerType) || given->TriggerType == TASK_TIME_TRIGGER_ONCE)
		memset(&kept->Type, 0, sizeof kept->Type);
	self->of->changed = TRUE;
	return S_OK;
}

static HRESULT WINAPI trigger_get(ITaskTrigger *face, PTASK_TRIGGER out)
{
	const trigger *const self = trigger_of(face);
	if (!out)
		return E_INVALIDARG;
	if (self->at >= self->of->trigger_count)
		return E_FAIL;
	const TASK_TRIGGER *const kept = self->of->triggers + self->at;
	/* What the type has no use for stays as the caller had it. */
	const TRIGGER_TYPE_UNION its = out->Type;
	*out = *kept;
	out->cbTriggerSize = sizeof *out;
	out->Type = its;
	switch (kept->TriggerType) {
	case TASK_TIME_TRIGGER_DAILY:
		out->Type.Daily = kept->Type.Daily;
		break;
	case TASK_TIME_TRIGGER_WEEKLY:
		out->Type.Weekly = kept->Type.Weekly;
		break;
	case TASK_TIME_TRIGGER_MONTHLYDATE:
		out->Type.MonthlyDate = kept->Type.MonthlyDate;
		break;
	case TASK_TIME_TRIGGER_MONTHLYDOW:
		out->Type.MonthlyDOW = kept->Type.MonthlyDOW;
		break;
	default:
		break;
	}
	return S_OK;
}

static HRESULT WINAPI trigger_text(ITaskTrigger *face, LPWSTR *out)
{
	const trigger *const self = trigger_of(face);
	if (!out)
		return E_INVALIDARG;
	return self->at >= self->of->trigger_count ? E_FAIL : describe_trigger(self->of->triggers + self->at, out);
}

static ITaskTriggerVtbl trigger_calls = {trigger_query, trigger_add, trigger_release, trigger_set, trigger_get, trigger_text};

static HRESULT make_trigger(task *of, WORD at, ITaskTrigger **out)
{
	trigger *const made = memory(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->ITaskTrigger_iface.lpVtbl = &trigger_calls;
	made->held = 1;
	made->of = of;
	made->at = at;
	ITask_AddRef(&of->ITask_iface);
	*out = &made->ITaskTrigger_iface;
	return S_OK;
}

/* ---- a task ---- */

static task *task_of(ITask *face) { return CONTAINING_RECORD(face, task, ITask_iface); }

static HRESULT WINAPI task_query(ITask *face, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IScheduledWorkItem) || IsEqualGUID(iid, &IID_ITask))
		*out = face;
	else if (IsEqualGUID(iid, &IID_IPersist) || IsEqualGUID(iid, &IID_IPersistFile))
		*out = &task_of(face)->IPersistFile_iface;
	else if (IsEqualGUID(iid, &IID_IProvideTaskPage))
		*out = &task_of(face)->IProvideTaskPage_iface;
	else
		return E_NOINTERFACE;
	ITask_AddRef(face);
	return S_OK;
}

static ULONG WINAPI task_add(ITask *face) { return InterlockedIncrement(&task_of(face)->held); }

static ULONG WINAPI task_release(ITask *face)
{
	task *const self = task_of(face);
	const ULONG left = InterlockedDecrement(&self->held);
	if (left)
		return left;
	clear_task(self);
	forget(self);
	return 0;
}

static HRESULT WINAPI task_create_trigger(ITask *face, WORD *index, ITaskTrigger **out)
{
	task *const self = task_of(face);
	SYSTEMTIME now;
	if (!index || !out)
		return E_INVALIDARG;
	TASK_TRIGGER *const grown = memory((self->trigger_count + 1) * sizeof *grown);
	if (!grown)
		return E_OUTOFMEMORY;
	memcpy(grown, self->triggers, self->trigger_count * sizeof *grown);
	GetLocalTime(&now);
	grown[self->trigger_count] = (TASK_TRIGGER){.cbTriggerSize = sizeof *grown, .wBeginYear = now.wYear, .wBeginMonth = now.wMonth, .wBeginDay = now.wDay, .wStartHour = now.wHour,
		.wStartMinute = now.wMinute, .rgFlags = TASK_TRIGGER_FLAG_DISABLED, .TriggerType = TASK_TIME_TRIGGER_DAILY, .Type.Daily.DaysInterval = 1};
	forget(self->triggers);
	self->triggers = grown;
	*index = self->trigger_count++;
	self->changed = TRUE;
	return make_trigger(self, *index, out);
}

static HRESULT WINAPI task_delete_trigger(ITask *face, WORD at)
{
	task *const self = task_of(face);
	if (at >= self->trigger_count)
		return SCHED_E_TRIGGER_NOT_FOUND;
	--self->trigger_count;
	memmove(self->triggers + at, self->triggers + at + 1, (self->trigger_count - at) * sizeof *self->triggers);
	self->changed = TRUE;
	return S_OK;
}

static HRESULT WINAPI task_trigger_count(ITask *face, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = task_of(face)->trigger_count;
	return S_OK;
}

static HRESULT WINAPI task_trigger(ITask *face, WORD at, ITaskTrigger **out)
{
	task *const self = task_of(face);
	if (!out)
		return E_INVALIDARG;
	return at < self->trigger_count ? make_trigger(self, at, out) : SCHED_E_TRIGGER_NOT_FOUND;
}

static HRESULT WINAPI task_trigger_text(ITask *face, WORD at, LPWSTR *out)
{
	const task *const self = task_of(face);
	if (!out)
		return E_INVALIDARG;
	return at < self->trigger_count ? describe_trigger(self->triggers + at, out) : SCHED_E_TRIGGER_NOT_FOUND;
}

/* The first time not before one at which any trigger starts the task. */
static INT64 next_of_task(const task *self, INT64 from)
{
	INT64 best = NO_TIME;
	for (WORD at = 0; at < self->trigger_count; ++at) {
		const INT64 time = next_of(self->triggers + at, from);
		if (time != NO_TIME && (best == NO_TIME || time < best))
			best = time;
	}
	return best;
}
