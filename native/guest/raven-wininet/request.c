/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* The functions that open, send and read requests, in the synchronous mode or left to a thread that notifies the program. */

/* A task with what the operation needs once its function has returned. */
struct request_task {
	struct task task;
	const void *body;
	DWORD size;
	void *buffer;
	DWORD *count;
	INTERNET_BUFFERSW *buffers;
	BOOL wide, wait, owned;
};

static struct request_task *new_task(void)
{
	return take(sizeof(struct request_task));
}

HINTERNET WINAPI HttpOpenRequestW(HINTERNET parent, LPCWSTR verb, LPCWSTR path, LPCWSTR version, LPCWSTR referrer, LPCWSTR *types, DWORD flags,
	DWORD_PTR context)
{
	struct handle *connection = hold(parent, INTERNET_HANDLE_TYPE_CONNECT_HTTP), *request;
	const struct handle *session;
	struct text accept = {0};
	HINTERNET name;
	if (!connection)
		return NULL;
	request = make_handle(INTERNET_HANDLE_TYPE_HTTP_REQUEST, connection, flags, context);
	release(connection);
	if (!request)
		return (void *)(ULONG_PTR)fail(ERROR_NOT_ENOUGH_MEMORY);
	session = session_of(request);
	request->host = copy_text(connection->host);
	request->port = connection->port ? connection->port : flags & INTERNET_FLAG_SECURE ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
	request->verb = copy_text(verb && verb[0] ? verb : L"GET");
	request->path = escape_path(path && path[0] ? path : L"/");
	request->security = (flags & INTERNET_FLAG_IGNORE_CERT_CN_INVALID ? SECURITY_FLAG_IGNORE_CERT_CN_INVALID : 0) |
		(flags & INTERNET_FLAG_IGNORE_CERT_DATE_INVALID ? SECURITY_FLAG_IGNORE_CERT_DATE_INVALID : 0);
	for (; types && *types; ++types) {
		add_text(&accept, accept.length ? L", " : L"");
		add_text(&accept, *types);
	}
	if (accept.data)
		put_header(&request->sent, L"Accept", accept.data, HTTP_ADDREQ_FLAG_ADD);
	give_back(accept.data);
	if (referrer && referrer[0])
		put_header(&request->sent, L"Referer", referrer, HTTP_ADDREQ_FLAG_ADD);
	if (session->agent[0])
		put_header(&request->sent, L"User-Agent", session->agent, HTTP_ADDREQ_FLAG_ADD);
	if (flags & INTERNET_FLAG_KEEP_CONNECTION)
		put_header(&request->sent, L"Connection", L"Keep-Alive", HTTP_ADDREQ_FLAG_ADD);
	if (flags & (INTERNET_FLAG_RELOAD | INTERNET_FLAG_PRAGMA_NOCACHE))
		put_header(&request->sent, L"Cache-Control", L"no-cache", HTTP_ADDREQ_FLAG_ADD);
	if (flags & INTERNET_FLAG_PRAGMA_NOCACHE)
		put_header(&request->sent, L"Pragma", L"no-cache", HTTP_ADDREQ_FLAG_ADD);
	notify(request, INTERNET_STATUS_HANDLE_CREATED, &request->name, sizeof request->name);
	name = request->name;
	release(request);
	SetLastError(ERROR_SUCCESS);
	return name;
}

HINTERNET WINAPI HttpOpenRequestA(HINTERNET parent, LPCSTR verb, LPCSTR path, LPCSTR version, LPCSTR referrer, LPCSTR *types, DWORD flags,
	DWORD_PTR context)
{
	WCHAR *wide_verb = widen(verb), *wide_path = widen(path), *wide_referrer = widen(referrer), **wide_types = NULL;
	DWORD count = 0;
	HINTERNET name;
	while (types && types[count])
		++count;
	if (count)
		wide_types = take((count + 1) * sizeof *wide_types);
	for (DWORD index = 0; wide_types && index < count; ++index)
		wide_types[index] = widen(types[index]);
	name = HttpOpenRequestW(parent, wide_verb, wide_path, NULL, wide_referrer, (LPCWSTR *)wide_types, flags, context);
	for (DWORD index = 0; wide_types && index < count; ++index)
		give_back(wide_types[index]);
	give_back(wide_types);
	give_back(wide_verb);
	give_back(wide_path);
	give_back(wide_referrer);
	return name;
}

/* ---- sending ---- */

static void send_later(struct task *task)
{
	struct request_task *work = (struct request_task *)task;
	const DWORD error = perform(task->handle, work->body, work->size);
	if (work->owned)
		give_back((void *)work->body);
	complete(task->handle, !error, error);
}

/* Sends a request now or later. A body that is owned here is freed when it is sent. */
static BOOL send_request(struct handle *request, const void *body, DWORD size, BOOL owned)
{
	DWORD error;
	if (runs_later(request, request->context)) {
		struct request_task *work = new_task();
		if (!work)
			return fail(ERROR_NOT_ENOUGH_MEMORY);
		work->body = body;
		work->size = size;
		work->owned = owned;
		return run_later(request, &work->task, send_later);
	}
	error = perform(request, body, size);
	if (owned)
		give_back((void *)body);
	SetLastError(error);
	return !error;
}

BOOL WINAPI HttpSendRequestW(HINTERNET name, LPCWSTR lines, DWORD length, LPVOID body, DWORD size)
{
	struct handle *request = hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	BOOL result;
	if (!request)
		return FALSE;
	if (lines && length)
		put_lines(&request->sent, lines, length == (DWORD)-1 ? (SIZE_T)lstrlenW(lines) : length, HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE);
	result = send_request(request, body, body ? size : 0, FALSE);
	release(request);
	return result;
}

BOOL WINAPI HttpSendRequestA(HINTERNET name, LPCSTR lines, DWORD length, LPVOID body, DWORD size)
{
	WCHAR *wide = lines && length ? widen_part(lines, length) : NULL;
	const BOOL result = HttpSendRequestW(name, wide, wide ? (DWORD)-1 : 0, body, size);
	const DWORD error = GetLastError();
	give_back(wide);
	SetLastError(error);
	return result;
}

/* Starts a request whose body comes through InternetWriteFile; it goes to the server with HttpEndRequest. */
static BOOL begin_request(HINTERNET name, const WCHAR *lines, SIZE_T length, const void *body, DWORD size)
{
	struct handle *request = hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	BOOL result = TRUE;
	if (!request)
		return FALSE;
	if (lines && length)
		put_lines(&request->sent, lines, length, HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE);
	clear_bytes(&request->upload);
	request->gathering = TRUE;
	if (body && size)
		result = add_bytes(&request->upload, body, size);
	release(request);
	SetLastError(result ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY);
	return result;
}

BOOL WINAPI HttpSendRequestExW(HINTERNET name, INTERNET_BUFFERSW *in, INTERNET_BUFFERSW *out, DWORD flags, DWORD_PTR context)
{
	if (in && in->dwStructSize != sizeof *in)
		return fail(ERROR_INVALID_PARAMETER);
	if (!in || !in->lpcszHeader)
		return begin_request(name, NULL, 0, in ? in->lpvBuffer : NULL, in ? in->dwBufferLength : 0);
	return begin_request(name, in->lpcszHeader, in->dwHeadersLength == (DWORD)-1 ? (DWORD)lstrlenW(in->lpcszHeader) : in->dwHeadersLength, in->lpvBuffer,
		in->dwBufferLength);
}

BOOL WINAPI HttpSendRequestExA(HINTERNET name, INTERNET_BUFFERSA *in, INTERNET_BUFFERSA *out, DWORD flags, DWORD_PTR context)
{
	WCHAR *lines;
	BOOL result;
	if (in && in->dwStructSize != sizeof *in)
		return fail(ERROR_INVALID_PARAMETER);
	lines = in && in->lpcszHeader ? widen_part(in->lpcszHeader, in->dwHeadersLength) : NULL;
	result = begin_request(name, lines, lines ? lstrlenW(lines) : 0, in ? in->lpvBuffer : NULL, in ? in->dwBufferLength : 0);
	give_back(lines);
	return result;
}

BOOL WINAPI InternetWriteFile(HINTERNET name, LPCVOID buffer, DWORD size, DWORD *put)
{
	struct handle *file = hold(name, 0);
	DWORD error = 0;
	if (!file)
		return FALSE;
	if (!put || (size && !buffer)) {
		error = ERROR_INVALID_PARAMETER;
	} else {
		*put = 0;
		if (file->kind == INTERNET_HANDLE_TYPE_FTP_FILE)
			error = ftp_write(file, buffer, size, put);
		else if (file->kind != INTERNET_HANDLE_TYPE_HTTP_REQUEST)
			error = ERROR_INTERNET_INCORRECT_HANDLE_TYPE;
		else if (!file->gathering)
			error = ERROR_INTERNET_INCORRECT_HANDLE_STATE;
		else if (!add_bytes(&file->upload, buffer, size))
			error = ERROR_NOT_ENOUGH_MEMORY;
		else
			*put = size;
	}
	release(file);
	SetLastError(error);
	return !error;
}

static BOOL finish_request(HINTERNET name)
{
	struct handle *request = hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	struct bytes upload;
	BOOL result;
	if (!request)
		return FALSE;
	if (!request->gathering) {
		release(request);
		return fail(ERROR_INTERNET_INCORRECT_HANDLE_STATE);
	}
	upload = request->upload;
	memset(&request->upload, 0, sizeof request->upload);
	request->gathering = FALSE;
	/* Bytes are only added to it, so they start where the block does. */
	result = send_request(request, upload.data, (DWORD)upload.length, TRUE);
	release(request);
	return result;
}

BOOL WINAPI HttpEndRequestW(HINTERNET name, INTERNET_BUFFERSW *out, DWORD flags, DWORD_PTR context) { return finish_request(name); }
BOOL WINAPI HttpEndRequestA(HINTERNET name, INTERNET_BUFFERSA *out, DWORD flags, DWORD_PTR context) { return finish_request(name); }

/* ---- InternetOpenUrl ---- */

static DWORD open_target(struct handle *opened)
{
	if (opened->kind == INTERNET_HANDLE_TYPE_HTTP_REQUEST)
		return perform(opened, NULL, 0);
	return ERROR_SUCCESS;
}

static void open_later(struct task *task)
{
	struct handle *opened = task->handle;
	const DWORD error = open_target(opened);
	complete(opened, error ? 0 : (DWORD_PTR)opened->name, error);
	if (error)
		close_handle(opened);
}

/* A URL's connection has no name of its own to the program and goes with what was opened on it. */
static HINTERNET open_http(HINTERNET session, const struct url *url, const WCHAR *lines, DWORD length, DWORD flags, DWORD_PTR context)
{
	HINTERNET connection = InternetConnectW(session, url->host, url->port, url->user, url->password, INTERNET_SERVICE_HTTP, 0, 0), name;
	struct handle *parent, *request;
	DWORD error = 0;
	if (!connection)
		return NULL;
	if (url->scheme == INTERNET_SCHEME_HTTPS)
		flags |= INTERNET_FLAG_SECURE;
	name = HttpOpenRequestW(connection, NULL, url->path, NULL, NULL, NULL, flags, context);
	request = name ? hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST) : NULL;
	parent = hold(connection, 0);
	forget_name(parent);
	release(parent);
	if (!request)
		return NULL;
	if (lines && length)
		put_lines(&request->sent, lines, length == (DWORD)-1 ? (SIZE_T)lstrlenW(lines) : length, HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE);
	if (runs_later(request, context)) {
		struct request_task *work = new_task();
		if (work)
			run_later(request, &work->task, open_later);
		release(request);
		SetLastError(work ? ERROR_IO_PENDING : ERROR_NOT_ENOUGH_MEMORY);
		return NULL;
	}
	error = open_target(request);
	if (error) {
		close_handle(request);
		name = NULL;
	}
	release(request);
	SetLastError(error);
	return name;
}

static HINTERNET open_ftp(HINTERNET session, const struct url *url, DWORD flags, DWORD_PTR context)
{
	HINTERNET connection = InternetConnectW(session, url->host, url->port, url->user, url->password, INTERNET_SERVICE_FTP, flags & INTERNET_FLAG_PASSIVE, 0), name;
	struct handle *parent;
	DWORD error;
	if (!connection)
		return NULL;
	name = FtpOpenFileW(connection, url->path, GENERIC_READ, FTP_TRANSFER_TYPE_BINARY | (flags & ~3u), context);
	error = GetLastError();
	parent = hold(connection, 0);
	forget_name(parent);
	release(parent);
	SetLastError(error);
	return name;
}

HINTERNET WINAPI InternetOpenUrlW(HINTERNET name, LPCWSTR text, LPCWSTR lines, DWORD length, DWORD flags, DWORD_PTR context)
{
	struct handle *session = hold(name, INTERNET_HANDLE_TYPE_INTERNET);
	HINTERNET opened = NULL;
	struct url url;
	DWORD error;
	if (!session)
		return NULL;
	release(session);
	if (!text)
		return (void *)(ULONG_PTR)fail(ERROR_INVALID_PARAMETER);
	error = split_url(text, &url);
	if (error)
		return (void *)(ULONG_PTR)fail(error);
	if (url.scheme == INTERNET_SCHEME_HTTP || url.scheme == INTERNET_SCHEME_HTTPS)
		opened = open_http(name, &url, lines, length, flags, context);
	else if (url.scheme == INTERNET_SCHEME_FTP)
		opened = open_ftp(name, &url, flags, context);
	else
		SetLastError(ERROR_INTERNET_UNRECOGNIZED_SCHEME);
	error = GetLastError();
	clear_url(&url);
	SetLastError(error);
	return opened;
}

HINTERNET WINAPI InternetOpenUrlA(HINTERNET name, LPCSTR text, LPCSTR lines, DWORD length, DWORD flags, DWORD_PTR context)
{
	WCHAR *wide = widen(text), *wide_lines = lines && length ? widen_part(lines, length) : NULL;
	const HINTERNET opened = InternetOpenUrlW(name, wide, wide_lines, wide_lines ? (DWORD)-1 : 0, flags, context);
	const DWORD error = GetLastError();
	give_back(wide);
	give_back(wide_lines);
	SetLastError(error);
	return opened;
}

/* ---- reading ---- */

static struct handle *hold_file(HINTERNET name)
{
	struct handle *file = hold(name, 0);
	if (file && file->kind != INTERNET_HANDLE_TYPE_HTTP_REQUEST && file->kind != INTERNET_HANDLE_TYPE_FTP_FILE) {
		release(file);
		SetLastError(ERROR_INTERNET_INCORRECT_HANDLE_TYPE);
		return NULL;
	}
	return file;
}

static DWORD available(struct handle *file, DWORD *size)
{
	DWORD error;
	*size = 0;
	if (file->kind == INTERNET_HANDLE_TYPE_FTP_FILE)
		return ftp_available(file, size);
	if (file->source != INVALID_HANDLE_VALUE) {
		*size = file->size - file->position > 0x10000 ? 0x10000 : (DWORD)(file->size - file->position);
		return 0;
	}
	/* Moves the reading place first, which a read of nothing does. */
	if (file->moved && (error = read_response(file, NULL, 0, size)))
		return error;
	if (file->complete)
		return 0;
	return file->wire ? wire_available(file->wire, size) : ERROR_INTERNET_INCORRECT_HANDLE_STATE;
}

static void read_later(struct task *task)
{
	struct request_task *work = (struct request_task *)task;
	const DWORD error = read_response(task->handle, work->buffer, work->size, work->count);
	complete(task->handle, !error, error);
}

BOOL WINAPI InternetReadFile(HINTERNET name, LPVOID buffer, DWORD size, DWORD *got)
{
	struct handle *file = hold_file(name);
	DWORD error;
	if (!file)
		return FALSE;
	if (!got || (size && !buffer)) {
		release(file);
		return fail(ERROR_INVALID_PARAMETER);
	}
	if (runs_later(file, file->context) && !file->complete) {
		struct request_task *work = new_task();
		if (work) {
			work->buffer = buffer;
			work->size = size;
			work->count = got;
			run_later(file, &work->task, read_later);
		}
		release(file);
		return fail(work ? ERROR_IO_PENDING : ERROR_NOT_ENOUGH_MEMORY);
	}
	error = read_response(file, buffer, size, got);
	release(file);
	SetLastError(error);
	return !error;
}

/* What is there already, up to the size of the buffer, or with IRF_NO_WAIT unset the whole buffer. Both forms of the structure have the
 * buffer and its length in the same place. */
static DWORD read_buffers(struct handle *file, INTERNET_BUFFERSW *buffers, BOOL wait)
{
	DWORD size = buffers->dwBufferLength, ready, error;
	buffers->dwBufferLength = 0;
	if (!wait) {
		error = available(file, &ready);
		if (error)
			return error;
		if (ready < size)
			size = ready;
	}
	return size ? read_response(file, buffers->lpvBuffer, size, &buffers->dwBufferLength) : 0;
}

static void read_buffers_later(struct task *task)
{
	struct request_task *work = (struct request_task *)task;
	const DWORD error = read_buffers(task->handle, work->buffers, work->wait);
	complete(task->handle, !error, error);
}

BOOL WINAPI InternetReadFileExW(HINTERNET name, INTERNET_BUFFERSW *buffers, DWORD flags, DWORD_PTR context)
{
	struct handle *file;
	DWORD error;
	if (!buffers || buffers->dwStructSize != sizeof *buffers)
		return fail(ERROR_INVALID_PARAMETER);
	file = hold_file(name);
	if (!file)
		return FALSE;
	if (runs_later(file, file->context) && !(flags & IRF_SYNC) && !file->complete) {
		struct request_task *work = new_task();
		if (work) {
			work->buffers = buffers;
			work->wait = !(flags & IRF_NO_WAIT);
			run_later(file, &work->task, read_buffers_later);
		}
		release(file);
		return fail(work ? ERROR_IO_PENDING : ERROR_NOT_ENOUGH_MEMORY);
	}
	error = read_buffers(file, buffers, !(flags & IRF_NO_WAIT));
	release(file);
	SetLastError(error);
	return !error;
}

BOOL WINAPI InternetReadFileExA(HINTERNET name, INTERNET_BUFFERSA *buffers, DWORD flags, DWORD_PTR context)
{
	return InternetReadFileExW(name, (INTERNET_BUFFERSW *)buffers, flags, context);
}

static void ask_later(struct task *task)
{
	struct request_task *work = (struct request_task *)task;
	DWORD size = 0;
	const DWORD error = available(task->handle, &size);
	if (work->count)
		*work->count = size;
	complete(task->handle, !error, error);
}

BOOL WINAPI InternetQueryDataAvailable(HINTERNET name, DWORD *size, DWORD flags, DWORD_PTR context)
{
	struct handle *file;
	DWORD error, ready = 0;
	if (flags)
		return fail(ERROR_INVALID_PARAMETER);
	file = hold_file(name);
	if (!file)
		return FALSE;
	if (runs_later(file, file->context) && !file->complete) {
		struct request_task *work = new_task();
		if (work) {
			work->count = size;
			run_later(file, &work->task, ask_later);
		}
		release(file);
		return fail(work ? ERROR_IO_PENDING : ERROR_NOT_ENOUGH_MEMORY);
	}
	error = available(file, &ready);
	if (size)
		*size = ready;
	release(file);
	SetLastError(error);
	return !error;
}

DWORD WINAPI InternetSetFilePointer(HINTERNET name, LONG distance, PVOID high, DWORD method, DWORD_PTR context)
{
	struct handle *request = hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	LONGLONG place;
	DWORD error = 0;
	if (!request)
		return INVALID_SET_FILE_POINTER;
	place = high ? (LONGLONG)((ULONGLONG)*(LONG *)high << 32 | (DWORD)distance) : distance;
	if (!request->status || request->decode)
		error = ERROR_INTERNET_INVALID_OPERATION;
	else if (method == FILE_CURRENT)
		place += request->position;
	else if (method == FILE_END && request->has_size)
		place += request->size;
	else if (method != FILE_BEGIN)
		error = ERROR_INVALID_PARAMETER;
	if (!error && place < 0)
		error = ERROR_NEGATIVE_SEEK;
	if (!error && (ULONGLONG)place != request->position) {
		if (request->source != INVALID_HANDLE_VALUE) {
			LARGE_INTEGER to;
			to.QuadPart = place;
			SetFilePointerEx(request->source, to, NULL, FILE_BEGIN);
		} else {
			request->moved = TRUE;
		}
		request->position = place;
	}
	release(request);
	SetLastError(error);
	if (error)
		return INVALID_SET_FILE_POINTER;
	if (high)
		*(LONG *)high = (LONG)(place >> 32);
	return (DWORD)place;
}

/* ---- the file of an answer ---- */

BOOL WINAPI InternetLockRequestFile(HINTERNET name, HANDLE *lock)
{
	struct handle *request;
	if (!lock)
		return fail(ERROR_INVALID_PARAMETER);
	request = hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	if (!request)
		return FALSE;
	if (!request->file_name)
		open_data_file(request);
	/* An open file is what keeps it from going away. */
	*lock = request->file_name ? CreateFileW(request->file_name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE;
	release(request);
	if (*lock == INVALID_HANDLE_VALUE) {
		*lock = NULL;
		return fail(ERROR_FILE_NOT_FOUND);
	}
	return TRUE;
}

BOOL WINAPI InternetUnlockRequestFile(HANDLE lock)
{
	return CloseHandle(lock);
}
