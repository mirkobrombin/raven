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
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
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

static void write_to(const task *from, sink *to)
{
	SIZE_T triggers = FIRST_STRING;
	for (int at = 0; at < TEXTS; ++at)
		triggers += 2 + (from->texts[at] && *from->texts[at] ? (lstrlenW(from->texts[at]) + 1) * sizeof(WCHAR) : 0);
	/* The data of the program, and the eight bytes the scheduler keeps for itself. */
	triggers += 2 + from->data_size + 2 + 8;
	const job_head head = {PRODUCT, FORMAT, from->id, FIRST_STRING, (WORD)triggers, from->retries, from->retry_interval, from->idle_deadline, from->idle_wait, from->priority, from->longest, from->exit_code,
		from->status, from->flags | FILE_FLAGS, from->last_run};
	const DWORD reserved[2] = {SCHED_S_TASK_HAS_NOT_RUN, from->task_flags};
	put(to, &head, sizeof head);
	put_word(to, 0);
	for (int at = 0; at < TEXTS; ++at) {
		const WORD count = from->texts[at] && *from->texts[at] ? (WORD)(lstrlenW(from->texts[at]) + 1) : 0;
		put_word(to, count);
		put(to, from->texts[at], count * sizeof(WCHAR));
	}
	put_word(to, from->data_size);
	put(to, from->data, from->data_size);
	put_word(to, sizeof reserved);
	put(to, reserved, sizeof reserved);
	put_word(to, from->trigger_count);
	put(to, from->triggers, from->trigger_count * TRIGGER_SIZE);
}

HRESULT write_task(task *from, const WCHAR *path, BOOL replace)
{
	sink measured = {0};
	DWORD done;
	HKEY key;
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, replace ? CREATE_ALWAYS : CREATE_NEW, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return last_error();
	find_status(from);
	write_to(from, &measured);
	sink made = {memory(measured.size)};
	HRESULT status = made.data ? S_OK : E_OUTOFMEMORY;
	if (made.data) {
		write_to(from, &made);
		status = WriteFile(file, made.data, (DWORD)made.size, &done, NULL) && done == made.size ? S_OK : last_error();
	}
	forget(made.data);
	CloseHandle(file);
	if (SUCCEEDED(status)) {
		from->changed = FALSE;
		if (from->account && !RegCreateKeyExW(HKEY_LOCAL_MACHINE, accounts_key, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL)) {
			RegSetValueExW(key, name_of(path), 0, REG_SZ, (const BYTE *)from->account, (lstrlenW(from->account) + 1) * sizeof(WCHAR));
			RegCloseKey(key);
		}
	}
	return status;
}

/* ---- running ---- */

/* The process that runs a task, if it is the same that was started. */
static HANDLE process_of(const task *self, DWORD access)
{
	running kept;
	DWORD size = sizeof kept;
	FILETIME since, rest;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, running_key, name_of(self->path), RRF_RT_REG_BINARY, NULL, &kept, &size) || size != sizeof kept)
		return NULL;
	const HANDLE process = OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, kept.process);
	if (process && GetProcessTimes(process, &since, &rest, &rest, &rest) && !CompareFileTime(&since, &kept.since) && WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
		return process;
	if (process)
		CloseHandle(process);
	return NULL;
}

void find_status(task *self)
{
	const HANDLE process = process_of(self, 0);
	if (process) {
		CloseHandle(process);
		self->status = SCHED_S_TASK_RUNNING;
	} else if (self->flags & TASK_FLAG_DISABLED)
		self->status = SCHED_S_TASK_DISABLED;
	else if (!self->trigger_count)
		self->status = SCHED_S_TASK_NOT_SCHEDULED;
	else
		self->status = self->last_run.wYear ? SCHED_S_TASK_READY : SCHED_S_TASK_HAS_NOT_RUN;
}

typedef struct watched {
	HANDLE process;
	WCHAR path[MAX_PATH];
} watched;

/* Held while a result is written: who has read it may delete the file at once, which has to be closed by then. */
static SRWLOCK results = SRWLOCK_INIT;

/* The file of a task changes where it is, so that whoever has it open sees what came of it. */
static void write_result(const WCHAR *path, const DWORD *exit_code, const SYSTEMTIME *when)
{
	DWORD done;
	AcquireSRWLockExclusive(&results);
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (file != INVALID_HANDLE_VALUE) {
		if (exit_code && SetFilePointer(file, offsetof(job_head, exit_code), NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER)
			WriteFile(file, exit_code, sizeof *exit_code, &done, NULL);
		if (when && SetFilePointer(file, offsetof(job_head, last_run), NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER)
			WriteFile(file, when, sizeof *when, &done, NULL);
		CloseHandle(file);
	}
	ReleaseSRWLockExclusive(&results);
}

HRESULT delete_task(const WCHAR *path)
{
	AcquireSRWLockExclusive(&results);
	const HRESULT status = DeleteFileW(path) ? S_OK : last_error();
	ReleaseSRWLockExclusive(&results);
	return status;
}

static DWORD WINAPI watch(void *context)
{
	watched *const of = context;
	DWORD exit_code;
	WaitForSingleObject(of->process, INFINITE);
	if (GetExitCodeProcess(of->process, &exit_code))
		write_result(of->path, &exit_code, NULL);
	CloseHandle(of->process);
	forget(of);
	return 0;
}

static void remember(const task *self, HANDLE process, DWORD id)
{
	running kept = {id};
	FILETIME rest;
	HKEY key;
	GetProcessTimes(process, &kept.since, &rest, &rest, &rest);
	if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, running_key, 0, NULL, REG_OPTION_VOLATILE, KEY_SET_VALUE, NULL, &key, NULL))
		return;
	RegSetValueExW(key, name_of(self->path), 0, REG_BINARY, (const BYTE *)&kept, sizeof kept);
	RegCloseKey(key);
}

HRESULT run_task(task *self)
{
	const WCHAR *const program = self->texts[TEXT_APPLICATION], *const parameters = self->texts[TEXT_PARAMETERS], *const folder = self->texts[TEXT_FOLDER];
	STARTUPINFOW startup = {.cb = sizeof startup};
	PROCESS_INFORMATION started;
	SYSTEMTIME now;
	if (self->status == SCHED_S_TASK_NOT_SCHEDULED || !program || !*program)
		return SCHED_E_TASK_NOT_READY;
	WCHAR *const line = memory((lstrlenW(program) + (parameters ? lstrlenW(parameters) : 0) + 4) * sizeof *line);
	if (!line)
		return E_OUTOFMEMORY;
	lstrcatW(line, L"\"");
	lstrcatW(line, program);
	lstrcatW(line, L"\"");
	if (parameters && *parameters) {
		lstrcatW(line, L" ");
		lstrcatW(line, parameters);
	}
	const BOOL runs = CreateProcessW(NULL, line, NULL, NULL, FALSE, self->priority | CREATE_NEW_CONSOLE, NULL, folder && *folder ? folder : NULL, &startup, &started);
	const HRESULT status = runs ? S_OK : last_error();
	forget(line);
	if (!runs)
		return status;
	CloseHandle(started.hThread);
	remember(self, started.hProcess, started.dwProcessId);
	GetLocalTime(&now);
	write_result(self->path, NULL, &now);
	watched *const of = memory(sizeof *of);
	HMODULE stay;
	/* The thread that waits for the end keeps the library where it is. */
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (const WCHAR *)watch, &stay);
	HANDLE thread = NULL;
	if (of) {
		of->process = started.hProcess;
		lstrcpynW(of->path, self->path, MAX_PATH);
		thread = CreateThread(NULL, 0, watch, of, 0, NULL);
	}
	if (thread)
		CloseHandle(thread);
	else {
		CloseHandle(started.hProcess);
		forget(of);
	}
	return S_OK;
}

HRESULT end_task(task *self)
{
	const HANDLE process = process_of(self, PROCESS_TERMINATE);
	if (!process)
		return SCHED_E_TASK_NOT_RUNNING;
	const HRESULT status = TerminateProcess(process, 1) ? S_OK : last_error();
	CloseHandle(process);
	return status;
}
