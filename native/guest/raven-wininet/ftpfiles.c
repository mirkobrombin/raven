/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "ftp.h"

/* The FTP functions. Each is a job that is done at once, or by a thread in a session of the asynchronous mode; the two answer the same
 * result, the one from the function and the other with INTERNET_STATUS_REQUEST_COMPLETE. */

struct job {
	struct task task;
	DWORD (*act)(struct job *job);
	struct handle *connection;
	/* The remote name, and the local one or the new remote one. */
	WCHAR *remote, *other;
	DWORD flags, access, attributes;
	BOOL refuse, wide, expect;
	DWORD_PTR context, result;
	void *out;
	DWORD *size;
};

static void free_job(struct job *job)
{
	give_back(job->remote);
	give_back(job->other);
	give_back(job);
}

static void act_later(struct task *task)
{
	struct job *const job = (struct job *)task;
	struct handle *const connection = task->handle;
	const INTERNET_STATUS_CALLBACK callback = connection->callback;
	INTERNET_ASYNC_RESULT answer;
	answer.dwError = job->act(job);
	answer.dwResult = answer.dwError ? 0 : job->result;
	if (callback)
		callback(connection->name, job->context, INTERNET_STATUS_REQUEST_COMPLETE, &answer, sizeof answer);
	/* The queue frees the job itself. */
	give_back(job->remote);
	give_back(job->other);
}

/* Does a job, or queues it. The texts of the job belong to it from here on. */
static DWORD_PTR dispatch(HINTERNET name, const struct job *wanted, DWORD (*act)(struct job *))
{
	struct job *job = take(sizeof *job);
	struct handle *connection;
	DWORD_PTR result = 0;
	DWORD error;
	if (!job) {
		give_back(wanted->remote);
		give_back(wanted->other);
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	}
	*job = *wanted;
	job->act = act;
	job->result = TRUE;
	connection = hold(name, INTERNET_HANDLE_TYPE_CONNECT_FTP);
	if (!connection) {
		error = GetLastError();
		free_job(job);
		return fail(error);
	}
	job->connection = connection;
	if (!job->context)
		job->context = connection->context;
	if (runs_later(connection, job->context)) {
		run_later(connection, &job->task, act_later);
		error = ERROR_IO_PENDING;
	} else {
		error = act(job);
		result = error ? 0 : job->result;
		free_job(job);
	}
	release(connection);
	SetLastError(error);
	return result;
}

/* ---- commands on names ---- */

static DWORD delete_file(struct job *job) { return ftp_command(job->connection, "DELE", job->remote, NULL, NULL); }
static DWORD make_directory(struct job *job) { return ftp_command(job->connection, "MKD", job->remote, NULL, NULL); }
static DWORD remove_directory(struct job *job) { return ftp_command(job->connection, "RMD", job->remote, NULL, NULL); }
static DWORD change_directory(struct job *job) { return ftp_command(job->connection, "CWD", job->remote, NULL, NULL); }

static DWORD rename_file(struct job *job)
{
	const DWORD error = ftp_command(job->connection, "RNFR", job->remote, NULL, NULL);
	return error ? error : ftp_command(job->connection, "RNTO", job->other, NULL, NULL);
}

static DWORD_PTR on_name(HINTERNET name, WCHAR *remote, DWORD (*act)(struct job *))
{
	struct job job = {.remote = remote};
	if (!remote || !remote[0]) {
		give_back(remote);
		return fail(ERROR_INVALID_PARAMETER);
	}
	return dispatch(name, &job, act);
}

#define ON_NAME(function, act) \
	BOOL WINAPI function##W(HINTERNET name, LPCWSTR remote) { return on_name(name, copy_text(remote), act) != 0; } \
	BOOL WINAPI function##A(HINTERNET name, LPCSTR remote) { return on_name(name, widen(remote), act) != 0; }

ON_NAME(FtpDeleteFile, delete_file)
ON_NAME(FtpCreateDirectory, make_directory)
ON_NAME(FtpRemoveDirectory, remove_directory)
ON_NAME(FtpSetCurrentDirectory, change_directory)

static BOOL rename_names(HINTERNET name, WCHAR *from, WCHAR *to)
{
	struct job job = {.remote = from, .other = to};
	if (!from || !to) {
		give_back(from);
		give_back(to);
		return fail(ERROR_INVALID_PARAMETER);
	}
	return dispatch(name, &job, rename_file) != 0;
}

BOOL WINAPI FtpRenameFileW(HINTERNET name, LPCWSTR from, LPCWSTR to) { return rename_names(name, copy_text(from), copy_text(to)); }
BOOL WINAPI FtpRenameFileA(HINTERNET name, LPCSTR from, LPCSTR to) { return rename_names(name, widen(from), widen(to)); }

/* 257 "/a ""quoted"" name" is the current directory. */
static DWORD current_directory(struct job *job)
{
	struct bytes path = {0};
	char *answer = NULL;
	WCHAR *text;
	DWORD error = ftp_command(job->connection, "PWD", NULL, NULL, &answer);
	const char *at = answer;
	while (!error && at && *at && *at != '"')
		++at;
	if (!error && (!at || !*at))
		error = ERROR_INTERNET_EXTENDED_ERROR;
	if (error) {
		give_back(answer);
		return error;
	}
	for (++at; *at && (*at != '"' || at[1] == '"'); at += *at == '"' ? 2 : 1)
		add_bytes(&path, at, 1);
	add_bytes(&path, "", 1);
	text = widen((const char *)path.data);
	if (!text)
		error = ERROR_NOT_ENOUGH_MEMORY;
	else if (!give_text(text, job->out, job->size, job->wide, TRUE))
		error = GetLastError();
	give_back(text);
	give_back(answer);
	clear_bytes(&path);
	return error;
}

static BOOL ask_directory(HINTERNET name, void *buffer, DWORD *size, BOOL wide)
{
	struct job job = {.out = buffer, .size = size, .wide = wide};
	return size ? dispatch(name, &job, current_directory) != 0 : fail(ERROR_INVALID_PARAMETER);
}

BOOL WINAPI FtpGetCurrentDirectoryW(HINTERNET name, LPWSTR buffer, DWORD *size) { return ask_directory(name, buffer, size, TRUE); }
BOOL WINAPI FtpGetCurrentDirectoryA(HINTERNET name, LPSTR buffer, DWORD *size) { return ask_directory(name, buffer, size, FALSE); }

/* ---- files ---- */

/* Opens a transfer as a handle, which the caller holds. The program hears nothing of it until it is given to the program. */
static DWORD open_transfer(struct job *job, const char *verb, const WCHAR *argument, BOOL writing, struct handle **out)
{
	struct handle *file = make_handle(INTERNET_HANDLE_TYPE_FTP_FILE, job->connection, job->flags, 0);
	DWORD error;
	*out = NULL;
	if (!file)
		return ERROR_NOT_ENOUGH_MEMORY;
	error = ftp_open(file, verb, argument, job->flags, writing);
	if (error) {
		close_handle(file);
		release(file);
		return error;
	}
	*out = file;
	return 0;
}

static DWORD give_handle(struct job *job, struct handle *file)
{
	file->context = job->context;
	job->result = (DWORD_PTR)file->name;
	notify(file, INTERNET_STATUS_HANDLE_CREATED, &file->name, sizeof file->name);
	release(file);
	return 0;
}

static DWORD open_file(struct job *job)
{
	const BOOL writing = (job->access & GENERIC_WRITE) != 0;
	struct handle *file;
	const DWORD error = open_transfer(job, writing ? "STOR" : "RETR", job->remote, writing, &file);
	return error ? error : give_handle(job, file);
}

static HINTERNET open_named(HINTERNET name, WCHAR *remote, DWORD access, DWORD flags, DWORD_PTR context)
{
	struct job job = {.remote = remote, .access = access, .flags = flags, .context = context};
	if (!remote || (access != GENERIC_READ && access != GENERIC_WRITE) || (flags & FTP_TRANSFER_TYPE_MASK) == FTP_TRANSFER_TYPE_MASK) {
		give_back(remote);
		return (void *)(ULONG_PTR)fail(ERROR_INVALID_PARAMETER);
	}
	return (HINTERNET)dispatch(name, &job, open_file);
}

HINTERNET WINAPI FtpOpenFileW(HINTERNET name, LPCWSTR remote, DWORD access, DWORD flags, DWORD_PTR context)
{
	return open_named(name, copy_text(remote), access, flags, context);
}

HINTERNET WINAPI FtpOpenFileA(HINTERNET name, LPCSTR remote, DWORD access, DWORD flags, DWORD_PTR context)
{
	return open_named(name, widen(remote), access, flags, context);
}

DWORD WINAPI FtpGetFileSize(HINTERNET name, DWORD *high)
{
	struct handle *file = hold(name, INTERNET_HANDLE_TYPE_FTP_FILE);
	DWORD low = INVALID_FILE_SIZE;
	if (!file)
		return low;
	if (file->ftp_file && file->ftp_file->has_size) {
		low = (DWORD)file->ftp_file->size;
		if (high)
			*high = (DWORD)(file->ftp_file->size >> 32);
		SetLastError(ERROR_SUCCESS);
	} else {
		SetLastError(ERROR_INTERNET_EXTENDED_ERROR);
	}
	release(file);
	return low;
}

static DWORD get_file(struct job *job)
{
	HANDLE local = CreateFileW(job->other, GENERIC_WRITE, 0, NULL, job->refuse ? CREATE_NEW : CREATE_ALWAYS, job->attributes, NULL);
	struct handle *file;
	DWORD error;
	if (local == INVALID_HANDLE_VALUE)
		return GetLastError();
	error = open_transfer(job, "RETR", job->remote, FALSE, &file);
	while (!error) {
		BYTE part[16384];
		DWORD got = 0, put;
		error = ftp_read(file, part, sizeof part, &got);
		if (got && !WriteFile(local, part, got, &put, NULL))
			error = GetLastError();
		if (!got)
			break;
	}
	if (file) {
		close_handle(file);
		release(file);
	}
	CloseHandle(local);
	if (error)
		DeleteFileW(job->other);
	return error;
}

static BOOL get_named(HINTERNET name, WCHAR *remote, WCHAR *local, BOOL refuse, DWORD attributes, DWORD flags, DWORD_PTR context)
{
	struct job job = {.remote = remote, .other = local, .refuse = refuse, .attributes = attributes, .flags = flags, .context = context};
	if (!remote || !local) {
		give_back(remote);
		give_back(local);
		return fail(ERROR_INVALID_PARAMETER);
	}
	return dispatch(name, &job, get_file) != 0;
}

BOOL WINAPI FtpGetFileW(HINTERNET name, LPCWSTR remote, LPCWSTR local, BOOL refuse, DWORD attributes, DWORD flags, DWORD_PTR context)
{
	return get_named(name, copy_text(remote), copy_text(local), refuse, attributes, flags, context);
}

BOOL WINAPI FtpGetFileA(HINTERNET name, LPCSTR remote, LPCSTR local, BOOL refuse, DWORD attributes, DWORD flags, DWORD_PTR context)
{
	return get_named(name, widen(remote), widen(local), refuse, attributes, flags, context);
}

BOOL WINAPI FtpGetFileEx(HINTERNET name, LPCSTR remote, LPCWSTR local, BOOL refuse, DWORD attributes, DWORD flags, DWORD_PTR context)
{
	return get_named(name, widen(remote), copy_text(local), refuse, attributes, flags, context);
}

static DWORD put_file(struct job *job)
{
	HANDLE local = CreateFileW(job->other, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	struct handle *file;
	DWORD error;
	if (local == INVALID_HANDLE_VALUE)
		return GetLastError();
	error = open_transfer(job, "STOR", job->remote, TRUE, &file);
	while (!error) {
		BYTE part[16384];
		DWORD got = 0, put = 0;
		if (!ReadFile(local, part, sizeof part, &got, NULL))
			error = GetLastError();
		else if (!got)
			break;
		else
			error = ftp_write(file, part, got, &put);
	}
	if (file) {
		/* The server says only now whether it has kept the file. */
		const DWORD end = ftp_end(file);
		error = error ? error : end;
		close_handle(file);
		release(file);
	}
	CloseHandle(local);
	return error;
}

static BOOL put_named(HINTERNET name, WCHAR *local, WCHAR *remote, DWORD flags, DWORD_PTR context)
{
	struct job job = {.remote = remote, .other = local, .flags = flags, .context = context};
	if (!remote || !local) {
		give_back(remote);
		give_back(local);
		return fail(ERROR_INVALID_PARAMETER);
	}
	return dispatch(name, &job, put_file) != 0;
}

BOOL WINAPI FtpPutFileW(HINTERNET name, LPCWSTR local, LPCWSTR remote, DWORD flags, DWORD_PTR context)
{
	return put_named(name, copy_text(local), copy_text(remote), flags, context);
}

BOOL WINAPI FtpPutFileA(HINTERNET name, LPCSTR local, LPCSTR remote, DWORD flags, DWORD_PTR context)
{
	return put_named(name, widen(local), widen(remote), flags, context);
}

BOOL WINAPI FtpPutFileEx(HINTERNET name, LPCWSTR local, LPCSTR remote, DWORD flags, DWORD_PTR context)
{
	return put_named(name, copy_text(local), widen(remote), flags, context);
}

/* ---- commands of the program's own ---- */

static DWORD own_command(struct job *job)
{
	struct handle *file;
	char *command;
	DWORD error;
	if (!job->expect)
		return ftp_command(job->connection, "", job->remote, NULL, NULL);
	command = narrow(job->remote);
	if (!command)
		return ERROR_NOT_ENOUGH_MEMORY;
	error = open_transfer(job, command, NULL, FALSE, &file);
	give_back(command);
	if (error)
		return error;
	*(HINTERNET *)job->out = file->name;
	give_handle(job, file);
	/* The function answers whether it was done; the handle is in its parameter. */
	job->result = TRUE;
	return 0;
}

static BOOL command_named(HINTERNET name, BOOL expect, DWORD flags, WCHAR *command, DWORD_PTR context, HINTERNET *out)
{
	struct job job = {.remote = command, .expect = expect, .flags = flags, .context = context, .out = out};
	if (!command || !command[0] || (expect && !out) || find_character(command, L'\r') || find_character(command, L'\n')) {
		give_back(command);
		return fail(ERROR_INVALID_PARAMETER);
	}
	return dispatch(name, &job, own_command) != 0;
}

BOOL WINAPI FtpCommandW(HINTERNET name, BOOL expect, DWORD flags, LPCWSTR command, DWORD_PTR context, HINTERNET *out)
{
	return command_named(name, expect, flags, copy_text(command), context, out);
}

BOOL WINAPI FtpCommandA(HINTERNET name, BOOL expect, DWORD flags, LPCSTR command, DWORD_PTR context, HINTERNET *out)
{
	return command_named(name, expect, flags, widen(command), context, out);
}

/* ---- listings ---- */

static void give_found(const WIN32_FIND_DATAW *found, void *out, BOOL wide)
{
	WIN32_FIND_DATAA *const ansi = out;
	if (!out)
		return;
	if (wide) {
		memcpy(out, found, sizeof *found);
		return;
	}
	memset(ansi, 0, sizeof *ansi);
	memcpy(ansi, found, offsetof(WIN32_FIND_DATAA, cFileName));
	WideCharToMultiByte(CP_ACP, 0, found->cFileName, -1, ansi->cFileName, sizeof ansi->cFileName - 1, NULL, NULL);
}

/* Lists a directory. Wildcards are matched here, as not every server knows them; the directory before them is the one listed. */
static DWORD find_first(struct job *job)
{
	const DWORD type = job->flags;
	struct handle *transfer, *found;
	WCHAR *directory = NULL;
	const WCHAR *pattern = NULL, *name = job->remote;
	WIN32_FIND_DATAW first;
	DWORD error;
	for (const WCHAR *at = job->remote; at && *at; ++at) {
		if (*at == L'/' || *at == L'\\')
			name = at + 1;
		else if (*at == L'*' || *at == L'?')
			pattern = name;
	}
	if (pattern) {
		directory = copy_part(job->remote, pattern - job->remote);
		if (!lstrcmpW(pattern, L"*.*"))
			pattern = L"*";
	}
	job->flags = (type & ~(DWORD)FTP_TRANSFER_TYPE_MASK) | FTP_TRANSFER_TYPE_ASCII;
	error = open_transfer(job, "LIST", pattern ? directory : job->remote, FALSE, &transfer);
	give_back(directory);
	if (error)
		return error;
	found = make_handle(INTERNET_HANDLE_TYPE_FTP_FIND, job->connection, type, job->context);
	if (found)
		found->listing = read_listing(transfer, pattern, &error);
	else
		error = ERROR_NOT_ENOUGH_MEMORY;
	close_handle(transfer);
	release(transfer);
	if (!error && !ftp_next(found, &first))
		error = ERROR_NO_MORE_FILES;
	if (error) {
		if (found) {
			close_handle(found);
			release(found);
		}
		return error;
	}
	give_found(&first, job->out, job->wide);
	return give_handle(job, found);
}

HINTERNET WINAPI FtpFindFirstFileW(HINTERNET name, LPCWSTR pattern, WIN32_FIND_DATAW *out, DWORD flags, DWORD_PTR context)
{
	const struct job job = {.remote = copy_text(pattern), .out = out, .flags = flags, .context = context, .wide = TRUE};
	return (HINTERNET)dispatch(name, &job, find_first);
}

HINTERNET WINAPI FtpFindFirstFileA(HINTERNET name, LPCSTR pattern, WIN32_FIND_DATAA *out, DWORD flags, DWORD_PTR context)
{
	const struct job job = {.remote = widen(pattern), .out = out, .flags = flags, .context = context};
	return (HINTERNET)dispatch(name, &job, find_first);
}

static BOOL find_next(HINTERNET name, void *out, BOOL wide)
{
	struct handle *found = hold(name, INTERNET_HANDLE_TYPE_FTP_FIND);
	WIN32_FIND_DATAW next;
	BOOL more;
	if (!found)
		return FALSE;
	/* The whole listing is here already, so this never waits. */
	EnterCriticalSection(&found->lock);
	more = ftp_next(found, &next);
	LeaveCriticalSection(&found->lock);
	release(found);
	if (!more)
		return fail(ERROR_NO_MORE_FILES);
	give_found(&next, out, wide);
	return TRUE;
}

BOOL WINAPI InternetFindNextFileW(HINTERNET name, LPVOID out) { return find_next(name, out, TRUE); }
BOOL WINAPI InternetFindNextFileA(HINTERNET name, LPVOID out) { return find_next(name, out, FALSE); }
