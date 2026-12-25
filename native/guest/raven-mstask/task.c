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

static BOOL has_trigger(const task *self, BOOL of_time)
{
	for (WORD at = 0; at < self->trigger_count; ++at)
		if (is_time_trigger(self->triggers[at].TriggerType) == of_time && !(self->triggers[at].rgFlags & TASK_TRIGGER_FLAG_DISABLED))
			return TRUE;
	return FALSE;
}

/* Whether nothing but what happens can start the task, or nothing at all. */
static HRESULT without_time(const task *self) { return has_trigger(self, FALSE) ? SCHED_S_EVENT_TRIGGER : SCHED_S_TASK_NO_VALID_TRIGGERS; }

static HRESULT WINAPI task_run_times(ITask *face, const LPSYSTEMTIME begin, const LPSYSTEMTIME end, WORD *count, LPSYSTEMTIME *out)
{
	const task *const self = task_of(face);
	if (!begin || !count || !out || !*count || *count > MOST_LISTED)
		return E_INVALIDARG;
	const WORD wanted = *count;
	const INT64 last = end ? minutes_of(end) : NO_TIME;
	*count = 0;
	*out = NULL;
	if (self->flags & TASK_FLAG_DISABLED)
		return SCHED_S_TASK_DISABLED;
	for (WORD at = 0; at < self->trigger_count; ++at)
		if (self->triggers[at].wBeginYear < FIRST_YEAR)
			return E_INVALIDARG;
	SYSTEMTIME *const times = CoTaskMemAlloc(wanted * sizeof *times);
	if (!times)
		return E_OUTOFMEMORY;
	/* A time in the middle of a minute is after that minute began. */
	INT64 from = minutes_of(begin) + (begin->wSecond || begin->wMilliseconds);
	for (INT64 time; *count < wanted && (time = next_of_task(self, from)) != NO_TIME && (last == NO_TIME || time < last); from = time + 1)
		time_of(time, times + (*count)++);
	if (*count) {
		*out = times;
		return *count == wanted ? S_OK : S_FALSE;
	}
	CoTaskMemFree(times);
	return has_trigger(self, TRUE) ? S_FALSE : without_time(self);
}

static HRESULT WINAPI task_next_run(ITask *face, SYSTEMTIME *out)
{
	const task *const self = task_of(face);
	SYSTEMTIME now;
	if (!out)
		return E_INVALIDARG;
	memset(out, 0, sizeof *out);
	if (self->flags & TASK_FLAG_DISABLED)
		return SCHED_S_TASK_DISABLED;
	GetLocalTime(&now);
	const INT64 time = next_of_task(self, minutes_of(&now) + 1);
	if (time == NO_TIME)
		return without_time(self);
	time_of(time, out);
	return S_OK;
}

static HRESULT WINAPI task_set_idle(ITask *face, WORD wait, WORD deadline)
{
	task *const self = task_of(face);
	self->idle_wait = wait;
	self->idle_deadline = deadline;
	self->changed = TRUE;
	return S_OK;
}
static HRESULT WINAPI task_get_idle(ITask *face, WORD *wait, WORD *deadline)
{
	if (!wait || !deadline)
		return E_INVALIDARG;
	*wait = task_of(face)->idle_wait;
	*deadline = task_of(face)->idle_deadline;
	return S_OK;
}

static HRESULT WINAPI task_run(ITask *face) { return run_task(task_of(face)); }
static HRESULT WINAPI task_terminate(ITask *face) { return end_task(task_of(face)); }
static HRESULT WINAPI task_edit(ITask *face, HWND parent, DWORD reserved) { return E_NOTIMPL; }

static HRESULT WINAPI task_last_run(ITask *face, SYSTEMTIME *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = task_of(face)->last_run;
	return out->wYear ? S_OK : SCHED_S_TASK_HAS_NOT_RUN;
}

static HRESULT WINAPI task_get_status(ITask *face, HRESULT *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = task_of(face)->status;
	return S_OK;
}

static HRESULT WINAPI task_exit_code(ITask *face, DWORD *out)
{
	const task *const self = task_of(face);
	if (!out)
		return E_INVALIDARG;
	*out = self->last_run.wYear ? self->exit_code : 0;
	return self->last_run.wYear ? S_OK : SCHED_S_TASK_HAS_NOT_RUN;
}

static HRESULT set_text(task *self, WCHAR **kept, const WCHAR *text)
{
	WCHAR *const made = text ? keep_text(text) : NULL;
	if (text && !made)
		return E_OUTOFMEMORY;
	forget(*kept);
	*kept = made;
	self->changed = TRUE;
	return S_OK;
}
static HRESULT get_text(const WCHAR *kept, WCHAR **out)
{
	if (!out)
		return E_INVALIDARG;
	return copy_text(kept ? kept : L"", out);
}

static HRESULT WINAPI task_set_comment(ITask *face, LPCWSTR text) { return text ? set_text(task_of(face), task_of(face)->texts + TEXT_COMMENT, text) : E_INVALIDARG; }
static HRESULT WINAPI task_get_comment(ITask *face, LPWSTR *out) { return get_text(task_of(face)->texts[TEXT_COMMENT], out); }
static HRESULT WINAPI task_set_creator(ITask *face, LPCWSTR text) { return text ? set_text(task_of(face), task_of(face)->texts + TEXT_CREATOR, text) : E_INVALIDARG; }
static HRESULT WINAPI task_get_creator(ITask *face, LPWSTR *out) { return get_text(task_of(face)->texts[TEXT_CREATOR], out); }

static HRESULT WINAPI task_set_data(ITask *face, WORD size, BYTE data[])
{
	task *const self = task_of(face);
	if (!size != !data)
		return E_INVALIDARG;
	BYTE *const kept = size ? memory(size) : NULL;
	if (size && !kept)
		return E_OUTOFMEMORY;
	if (size)
		memcpy(kept, data, size);
	forget(self->data);
	self->data = kept;
	self->data_size = size;
	self->changed = TRUE;
	return S_OK;
}
static HRESULT WINAPI task_get_data(ITask *face, WORD *size, BYTE **out)
{
	const task *const self = task_of(face);
	if (!size || !out)
		return E_INVALIDARG;
	*size = 0;
	*out = NULL;
	if (!self->data_size)
		return S_OK;
	if (!(*out = CoTaskMemAlloc(self->data_size)))
		return E_OUTOFMEMORY;
	memcpy(*out, self->data, self->data_size);
	*size = self->data_size;
	return S_OK;
}

static HRESULT WINAPI task_set_retries(ITask *face, WORD count) { return E_NOTIMPL; }
static HRESULT WINAPI task_get_retries(ITask *face, WORD *out) { return E_NOTIMPL; }
static HRESULT WINAPI task_set_retry_interval(ITask *face, WORD minutes) { return E_NOTIMPL; }
static HRESULT WINAPI task_get_retry_interval(ITask *face, WORD *out) { return E_NOTIMPL; }

static HRESULT set_number(task *self, DWORD *kept, DWORD value)
{
	*kept = value;
	self->changed = TRUE;
	return S_OK;
}
static HRESULT get_number(DWORD kept, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = kept;
	return S_OK;
}

static HRESULT WINAPI task_set_flags(ITask *face, DWORD flags) { return set_number(task_of(face), &task_of(face)->flags, flags & KNOWN_FLAGS); }
static HRESULT WINAPI task_get_flags(ITask *face, DWORD *out) { return get_number(task_of(face)->flags, out); }

/* Passwords are not kept, since whatever runs here runs as the one user there is. */
static HRESULT WINAPI task_set_account(ITask *face, LPCWSTR account, LPCWSTR password) { return account ? set_text(task_of(face), &task_of(face)->account, account) : E_INVALIDARG; }
static HRESULT WINAPI task_get_account(ITask *face, LPWSTR *out)
{
	const task *const self = task_of(face);
	if (!out)
		return E_INVALIDARG;
	return self->account ? copy_text(self->account, out) : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

/* The marks around a name are not kept. */
static HRESULT WINAPI task_set_application(ITask *face, LPCWSTR name)
{
	WCHAR **const kept = task_of(face)->texts + TEXT_APPLICATION;
	if (!name)
		return E_INVALIDARG;
	const BOOL marked = *name == '"';
	const HRESULT status = set_text(task_of(face), kept, name + marked);
	const int size = SUCCEEDED(status) ? lstrlenW(*kept) : 0;
	if (marked && size && (*kept)[size - 1] == '"')
		(*kept)[size - 1] = 0;
	return status;
}
static HRESULT WINAPI task_get_application(ITask *face, LPWSTR *out) { return get_text(task_of(face)->texts[TEXT_APPLICATION], out); }
static HRESULT WINAPI task_set_parameters(ITask *face, LPCWSTR text) { return text ? set_text(task_of(face), task_of(face)->texts + TEXT_PARAMETERS, text) : E_INVALIDARG; }
static HRESULT WINAPI task_get_parameters(ITask *face, LPWSTR *out) { return get_text(task_of(face)->texts[TEXT_PARAMETERS], out); }
static HRESULT WINAPI task_set_folder(ITask *face, LPCWSTR text) { return text ? set_text(task_of(face), task_of(face)->texts + TEXT_FOLDER, text) : E_INVALIDARG; }
static HRESULT WINAPI task_get_folder(ITask *face, LPWSTR *out) { return get_text(task_of(face)->texts[TEXT_FOLDER], out); }

static HRESULT WINAPI task_set_priority(ITask *face, DWORD priority)
{
	if (priority != NORMAL_PRIORITY_CLASS && priority != IDLE_PRIORITY_CLASS && priority != HIGH_PRIORITY_CLASS && priority != REALTIME_PRIORITY_CLASS)
		return E_INVALIDARG;
	return set_number(task_of(face), &task_of(face)->priority, priority);
}
static HRESULT WINAPI task_get_priority(ITask *face, DWORD *out) { return get_number(task_of(face)->priority, out); }
static HRESULT WINAPI task_set_task_flags(ITask *face, DWORD flags) { return set_number(task_of(face), &task_of(face)->task_flags, flags & KNOWN_FLAGS); }
static HRESULT WINAPI task_get_task_flags(ITask *face, DWORD *out) { return get_number(task_of(face)->task_flags, out); }
static HRESULT WINAPI task_set_longest(ITask *face, DWORD ms) { return set_number(task_of(face), &task_of(face)->longest, ms); }
static HRESULT WINAPI task_get_longest(ITask *face, DWORD *out) { return get_number(task_of(face)->longest, out); }

static ITaskVtbl task_calls = {task_query, task_add, task_release, task_create_trigger, task_delete_trigger, task_trigger_count, task_trigger, task_trigger_text, task_run_times, task_next_run,
	task_set_idle, task_get_idle, task_run, task_terminate, task_edit, task_last_run, task_get_status, task_exit_code, task_set_comment, task_get_comment, task_set_creator, task_get_creator,
	task_set_data, task_get_data, task_set_retries, task_get_retries, task_set_retry_interval, task_get_retry_interval, task_set_flags, task_get_flags, task_set_account, task_get_account,
	task_set_application, task_get_application, task_set_parameters, task_get_parameters, task_set_folder, task_get_folder, task_set_priority, task_get_priority, task_set_task_flags,
	task_get_task_flags, task_set_longest, task_get_longest};

/* ---- the file of a task ---- */

static task *task_of_file(IPersistFile *face) { return CONTAINING_RECORD(face, task, IPersistFile_iface); }
static HRESULT WINAPI file_query(IPersistFile *face, REFIID iid, void **out) { return ITask_QueryInterface(&task_of_file(face)->ITask_iface, iid, out); }
static ULONG WINAPI file_add(IPersistFile *face) { return ITask_AddRef(&task_of_file(face)->ITask_iface); }
static ULONG WINAPI file_release(IPersistFile *face) { return ITask_Release(&task_of_file(face)->ITask_iface); }

static HRESULT WINAPI file_class(IPersistFile *face, CLSID *out)
{
	*out = task_class;
	return S_OK;
}
static HRESULT WINAPI file_changed(IPersistFile *face) { return task_of_file(face)->changed ? S_OK : S_FALSE; }
static HRESULT WINAPI file_load(IPersistFile *face, LPCOLESTR path, DWORD mode) { return path ? read_task(task_of_file(face), path) : E_INVALIDARG; }

static HRESULT WINAPI file_save(IPersistFile *face, LPCOLESTR path, BOOL remember)
{
	task *const self = task_of_file(face);
	if (!path)
		return *self->path ? write_task(self, self->path, TRUE) : E_INVALIDARG;
	const BOOL changed = self->changed;
	const HRESULT status = write_task(self, path, FALSE);
	if (SUCCEEDED(status) && remember)
		lstrcpynW(self->path, path, MAX_PATH);
	else
		self->changed = changed;
	return status;
}
static HRESULT WINAPI file_saved(IPersistFile *face, LPCOLESTR path) { return S_OK; }
static HRESULT WINAPI file_current(IPersistFile *face, LPOLESTR *out)
{
	const task *const self = task_of_file(face);
	if (!out)
		return E_INVALIDARG;
	const HRESULT status = copy_text(*self->path ? self->path : L"*.job", out);
	return SUCCEEDED(status) && !*self->path ? S_FALSE : status;
}
static IPersistFileVtbl file_calls = {file_query, file_add, file_release, file_class, file_changed, file_load, file_save, file_saved, file_current};

/* The pages by which a user would change a task are not drawn. */
static task *task_of_pages(IProvideTaskPage *face) { return CONTAINING_RECORD(face, task, IProvideTaskPage_iface); }
static HRESULT WINAPI pages_query(IProvideTaskPage *face, REFIID iid, void **out) { return ITask_QueryInterface(&task_of_pages(face)->ITask_iface, iid, out); }
static ULONG WINAPI pages_add(IProvideTaskPage *face) { return ITask_AddRef(&task_of_pages(face)->ITask_iface); }
static ULONG WINAPI pages_release(IProvideTaskPage *face) { return ITask_Release(&task_of_pages(face)->ITask_iface); }
static HRESULT WINAPI pages_page(IProvideTaskPage *face, TASKPAGE which, BOOL persist, HPROPSHEETPAGE *out) { return E_NOTIMPL; }
static IProvideTaskPageVtbl pages_calls = {pages_query, pages_add, pages_release, pages_page};

HRESULT make_task(const WCHAR *path, task **out)
{
	task *const made = memory(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->ITask_iface.lpVtbl = &task_calls;
	made->IPersistFile_iface.lpVtbl = &file_calls;
	made->IProvideTaskPage_iface.lpVtbl = &pages_calls;
	made->held = 1;
	lstrcpynW(made->path, path, MAX_PATH);
	CoCreateGuid(&made->id);
	made->idle_wait = IDLE_WAIT;
	made->idle_deadline = IDLE_DEADLINE;
	made->priority = NORMAL_PRIORITY_CLASS;
	made->longest = THREE_DAYS;
	made->status = SCHED_S_TASK_NOT_SCHEDULED;
	*out = made;
	return S_OK;
}

/* ---- the list of tasks ---- */

static BOOL task_folder(WCHAR *out)
{
	return GetWindowsDirectoryW(out, MAX_PATH - 8) && lstrcatW(out, L"\\Tasks");
}

/* The file of a name, which has no extension but the one of tasks. A name that says where it is stays there, if there is such a folder. */
static HRESULT path_of(const WCHAR *name, WCHAR *out)
{
	const WCHAR *extension = NULL, *last = NULL;
	BOOL has_drive = FALSE;
	if (!name || !*name || !task_folder(out))
		return E_INVALIDARG;
	for (const WCHAR *at = name; *at; ++at) {
		if (*at == '*' || *at == '?')
			return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
		if (*at == '\\' || *at == '/') {
			last = at;
			extension = NULL;
		} else if (*at == '.')
			extension = at;
		has_drive |= *at == ':';
	}
	if ((extension && lstrcmpiW(extension, L".job")) || lstrlenW(out) + 1 + lstrlenW(name) + 5 > MAX_PATH)
		return E_INVALIDARG;
	if (last) {
		lstrcpynW(out, name, (int)(last - name) + 1);
		const DWORD attributes = GetFileAttributesW(out);
		if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
			return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
	}
	if (last || has_drive)
		*out = 0;
	else
		lstrcatW(out, L"\\");
	lstrcatW(out, name);
	if (!extension)
		lstrcatW(out, L".job");
	return S_OK;
}

static task_list *list_of(IEnumWorkItems *face) { return CONTAINING_RECORD(face, task_list, IEnumWorkItems_iface); }

static HRESULT WINAPI list_query(IEnumWorkItems *face, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IEnumWorkItems) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumWorkItems_AddRef(face);
	return S_OK;
}
static ULONG WINAPI list_add(IEnumWorkItems *face) { return InterlockedIncrement(&list_of(face)->held); }

static HRESULT WINAPI list_reset(IEnumWorkItems *face)
{
	task_list *const self = list_of(face);
	if (self->found != INVALID_HANDLE_VALUE)
		FindClose(self->found);
	self->found = INVALID_HANDLE_VALUE;
	self->ended = FALSE;
	self->passed = 0;
	return S_OK;
}

static ULONG WINAPI list_release(IEnumWorkItems *face)
{
	task_list *const self = list_of(face);
	const ULONG left = InterlockedDecrement(&self->held);
	if (left)
		return left;
	list_reset(face);
	forget(self);
	return 0;
}

/* The next name, which is in self->next. */
static BOOL step(task_list *self)
{
	WCHAR pattern[MAX_PATH];
	if (self->ended)
		return FALSE;
	if (self->found != INVALID_HANDLE_VALUE)
		self->ended = !FindNextFileW(self->found, &self->next);
	else {
		self->ended = !task_folder(pattern) || !lstrcatW(pattern, L"\\*.job") || (self->found = FindFirstFileW(pattern, &self->next)) == INVALID_HANDLE_VALUE;
	}
	self->passed += !self->ended;
	return !self->ended;
}

static HRESULT WINAPI list_next(IEnumWorkItems *face, ULONG wanted, LPWSTR **names, ULONG *fetched)
{
	task_list *const self = list_of(face);
	ULONG count = 0;
	if (!wanted || !names || (wanted > 1 && !fetched))
		return E_INVALIDARG;
	*names = NULL;
	if (fetched)
		*fetched = 0;
	WCHAR **const made = CoTaskMemAlloc(wanted * sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	while (count < wanted && step(self) && SUCCEEDED(copy_text(self->next.cFileName, made + count)))
		++count;
	if (count)
		*names = made;
	else
		CoTaskMemFree(made);
	if (fetched)
		*fetched = count;
	return count == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_skip(IEnumWorkItems *face, ULONG count)
{
	for (; count; --count)
		if (!step(list_of(face)))
			return S_FALSE;
	return S_OK;
}
static HRESULT WINAPI list_clone(IEnumWorkItems *face, IEnumWorkItems **out) { return out ? list_from(list_of(face)->passed, out) : E_INVALIDARG; }
static IEnumWorkItemsVtbl list_calls = {list_query, list_add, list_release, list_next, list_skip, list_reset, list_clone};

static HRESULT list_from(ULONG passed, IEnumWorkItems **out)
{
	task_list *const made = memory(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->IEnumWorkItems_iface.lpVtbl = &list_calls;
	made->held = 1;
	made->found = INVALID_HANDLE_VALUE;
	list_skip(&made->IEnumWorkItems_iface, passed);
	*out = &made->IEnumWorkItems_iface;
	return S_OK;
}

/* ---- the scheduler ---- */

static scheduler *scheduler_of(ITaskScheduler *face) { return CONTAINING_RECORD(face, scheduler, ITaskScheduler_iface); }

static HRESULT WINAPI scheduler_query(ITaskScheduler *face, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_ITaskScheduler) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	ITaskScheduler_AddRef(face);
	return S_OK;
}
static ULONG WINAPI scheduler_add(ITaskScheduler *face) { return InterlockedIncrement(&scheduler_of(face)->held); }
static ULONG WINAPI scheduler_release(ITaskScheduler *face)
{
	const ULONG left = InterlockedDecrement(&scheduler_of(face)->held);
	if (!left)
		forget(scheduler_of(face));
	return left;
}

/* Two backslashes and the name of this computer. */
static BOOL own_name(WCHAR *out)
{
	DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
	out[0] = out[1] = '\\';
	return GetComputerNameW(out + 2, &size);
}

static HRESULT WINAPI scheduler_set_computer(ITaskScheduler *face, LPCWSTR name)
{
	WCHAR own[MAX_COMPUTERNAME_LENGTH + 3];
	if (!own_name(own))
		return HRESULT_FROM_WIN32(GetLastError());
	if (name && lstrcmpiW(name, name[0] == '\\' && name[1] == '\\' ? own : own + 2))
		return HRESULT_FROM_WIN32(ERROR_BAD_NETPATH);
	lstrcpynW(scheduler_of(face)->computer, own, ARRAYSIZE(own));
	return S_OK;
}
static HRESULT WINAPI scheduler_get_computer(ITaskScheduler *face, LPWSTR *out) { return out ? copy_text(scheduler_of(face)->computer, out) : E_INVALIDARG; }
static HRESULT WINAPI scheduler_enum(ITaskScheduler *face, IEnumWorkItems **out) { return out ? list_from(0, out) : E_INVALIDARG; }

static HRESULT give(task *made, REFIID iid, IUnknown **out)
{
	void *face;
	const HRESULT status = ITask_QueryInterface(&made->ITask_iface, iid, &face);
	if (SUCCEEDED(status))
		*out = face;
	ITask_Release(&made->ITask_iface);
	return status;
}

static HRESULT WINAPI scheduler_activate(ITaskScheduler *face, LPCWSTR name, REFIID iid, IUnknown **out)
{
	WCHAR path[MAX_PATH];
	task *made;
	HRESULT status = out ? path_of(name, path) : E_INVALIDARG;
	if (FAILED(status) || FAILED(status = make_task(path, &made)))
		return status;
	if (FAILED(status = read_task(made, path))) {
		ITask_Release(&made->ITask_iface);
		return status;
	}
	return give(made, iid, out);
}

static HRESULT WINAPI scheduler_delete(ITaskScheduler *face, LPCWSTR name)
{
	WCHAR path[MAX_PATH];
	const HRESULT status = path_of(name, path);
	if (FAILED(status))
		return status;
	return DeleteFileW(path) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

static HRESULT WINAPI scheduler_new(ITaskScheduler *face, LPCWSTR name, REFCLSID clsid, REFIID iid, IUnknown **out)
{
	WCHAR path[MAX_PATH];
	task *made;
	HRESULT status;
	if (!IsEqualGUID(clsid, &task_class))
		return CLASS_E_CLASSNOTAVAILABLE;
	if (FAILED(status = out ? path_of(name, path) : E_INVALIDARG))
		return status;
	if (FAILED(status = make_task(path, &made)))
		return status;
	return give(made, iid, out);
}

static HRESULT WINAPI scheduler_add_item(ITaskScheduler *face, LPCWSTR name, IScheduledWorkItem *item)
{
	WCHAR path[MAX_PATH];
	IPersistFile *file;
	HRESULT status = item ? path_of(name, path) : E_INVALIDARG;
	if (FAILED(status) || FAILED(status = IScheduledWorkItem_QueryInterface(item, &IID_IPersistFile, (void **)&file)))
		return status;
	status = IPersistFile_Save(file, path, TRUE);
	IPersistFile_Release(file);
	return status;
}

static HRESULT WINAPI scheduler_is_type(ITaskScheduler *face, LPCWSTR name, REFIID iid)
{
	IUnknown *item;
	const HRESULT status = scheduler_activate(face, name, iid, &item);
	if (status == E_NOINTERFACE)
		return S_FALSE;
	if (SUCCEEDED(status))
		IUnknown_Release(item);
	return status;
}

static ITaskSchedulerVtbl scheduler_calls = {scheduler_query, scheduler_add, scheduler_release, scheduler_set_computer, scheduler_get_computer, scheduler_enum, scheduler_activate, scheduler_delete,
	scheduler_new, scheduler_add_item, scheduler_is_type};

HRESULT make_scheduler(REFIID iid, void **out)
{
	scheduler *const made = memory(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->ITaskScheduler_iface.lpVtbl = &scheduler_calls;
	made->held = 1;
	own_name(made->computer);
	const HRESULT status = scheduler_query(&made->ITaskScheduler_iface, iid, out);
	scheduler_release(&made->ITaskScheduler_iface);
	return status;
}
