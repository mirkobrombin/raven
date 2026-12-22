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
