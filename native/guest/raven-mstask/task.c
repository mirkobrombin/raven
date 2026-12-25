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
