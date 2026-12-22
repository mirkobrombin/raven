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
