/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The file of a task ([MS-TSCH] 2.4), and running what it names. What runs is kept beside the settings of the scheduler, for other programs that look at the task. */
#include "mstask.h"

/* The version of Windows, and that of the format. */
#define PRODUCT 0x0a00
#define FORMAT 1
/* The part whose size is always the same, and where in the file the first string and the triggers are said to be. */
#define FIXED 0x44
#define FIRST_STRING 0x46
#define TRIGGER_SIZE 48
#define MOST_FILE 0x100000
#define KNOWN_FLAGS 0x7fff
/* What Windows adds to the flags of any task it writes. */
#define FILE_FLAGS 0x01800000

static const WCHAR running_key[] = L"Software\\Microsoft\\SchedulingAgent\\Running", accounts_key[] = L"Software\\Microsoft\\SchedulingAgent\\Accounts";

#pragma pack(push, 1)
typedef struct job_head {
	WORD product, format;
	GUID id;
	WORD strings, triggers, retries, retry_interval, idle_deadline, idle_wait;
	DWORD priority, longest, exit_code, status, flags;
	SYSTEMTIME last_run;
} job_head;
#pragma pack(pop)

typedef struct running {
	DWORD process;
	FILETIME since;
} running;

static const WCHAR *name_of(const WCHAR *path)
{
	const WCHAR *name = path;
	for (; *path; ++path)
		if (*path == '\\')
			name = path + 1;
	return name;
}

/* ---- the file ---- */

typedef struct source {
	const BYTE *at, *end;
	BOOL bad;
} source;

static const BYTE *take(source *from, SIZE_T size)
{
	const BYTE *const at = from->at;
	if (from->bad || (SIZE_T)(from->end - at) < size) {
		from->bad = TRUE;
		return NULL;
	}
	from->at += size;
	return at;
}
static WORD take_word(source *from)
{
	const BYTE *const at = take(from, 2);
	return at ? (WORD)(at[0] | at[1] << 8) : 0;
}

static HRESULT read_from(task *into, source *from)
{
	job_head head;
	const BYTE *const start = from->at, *const fixed = take(from, sizeof head);
	if (!fixed)
		return SCHED_E_INVALID_TASK;
	memcpy(&head, fixed, sizeof head);
	if (head.format != FORMAT)
		return SCHED_E_UNKNOWN_OBJECT_VERSION;
	take_word(from);
	into->id = head.id;
	into->retries = head.retries;
	into->retry_interval = head.retry_interval;
	into->idle_deadline = head.idle_deadline;
	into->idle_wait = head.idle_wait;
	into->priority = head.priority;
	into->longest = head.longest;
	into->exit_code = head.exit_code;
	into->flags = head.flags & KNOWN_FLAGS;
	into->last_run = head.last_run;
	if (head.strings != from->at - start)
		return SCHED_E_INVALID_TASK;
	for (int at = 0; at < TEXTS; ++at) {
		const WORD count = take_word(from);
		const WCHAR *const text = count ? (const WCHAR *)take(from, count * sizeof(WCHAR)) : NULL;
		if (text && !text[count - 1])
			into->texts[at] = keep_text(text);
	}
	into->data_size = take_word(from);
	const BYTE *const data = into->data_size ? take(from, into->data_size) : NULL;
	if (data && (into->data = memory(into->data_size)))
		memcpy(into->data, data, into->data_size);
	else
		into->data_size = 0;
	const WORD reserved = take_word(from);
	const BYTE *const more = take(from, reserved);
	if (more && reserved >= 8)
		memcpy(&into->task_flags, more + 4, 4);
	const WORD count = take_word(from);
	const BYTE *const triggers = take(from, count * TRIGGER_SIZE);
	if (from->bad)
		return SCHED_E_INVALID_TASK;
	if (count && !(into->triggers = memory(count * sizeof *into->triggers)))
		return E_OUTOFMEMORY;
	for (WORD at = 0; at < count; ++at)
		memcpy(into->triggers + at, triggers + at * TRIGGER_SIZE, TRIGGER_SIZE);
	into->trigger_count = count;
	return S_OK;
}

static HRESULT last_error(void) { return HRESULT_FROM_WIN32(GetLastError()); }

HRESULT read_task(task *into, const WCHAR *path)
{
	LARGE_INTEGER size;
	DWORD done;
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return last_error();
	BYTE *const data = GetFileSizeEx(file, &size) && size.QuadPart <= MOST_FILE ? memory(size.LowPart + 1) : NULL;
	HRESULT status = data && ReadFile(file, data, size.LowPart, &done, NULL) && done == size.LowPart ? S_OK : SCHED_E_INVALID_TASK;
	CloseHandle(file);
	if (SUCCEEDED(status)) {
		source from = {data, data + done, FALSE};
		clear_task(into);
		status = read_from(into, &from);
	}
	forget(data);
	if (SUCCEEDED(status)) {
		WCHAR account[256];
		DWORD bytes = sizeof account;
		lstrcpynW(into->path, path, MAX_PATH);
		if (!RegGetValueW(HKEY_LOCAL_MACHINE, accounts_key, name_of(path), RRF_RT_REG_SZ, NULL, account, &bytes))
			into->account = keep_text(account);
		find_status(into);
		into->changed = FALSE;
	}
	return status;
}

typedef struct sink {
	BYTE *data;
	SIZE_T size;
} sink;
static void put(sink *to, const void *from, SIZE_T size)
{
	if (to->data && size)
		memcpy(to->data + to->size, from, size);
	to->size += size;
}
static void put_word(sink *to, WORD value) { put(to, &value, 2); }
