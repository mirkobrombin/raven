/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

HINSTANCE this_module;

/* Handles are numbers, as programs keep them in places too small for a pointer. */
#define FIRST_NAME 0xcc0004u

static CRITICAL_SECTION table_lock;
static struct handle **table;
static DWORD table_room;
static DWORD response_slot = TLS_OUT_OF_INDEXES;

/* What a server last answered to this thread, for InternetGetLastResponseInfo. */
struct response {
	DWORD error;
	SIZE_T length;
	char text[1];
};

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		WSADATA data;
		this_module = instance;
		InitializeCriticalSection(&table_lock);
		response_slot = TlsAlloc();
		WSAStartup(MAKEWORD(2, 2), &data);
	} else if (reason == DLL_THREAD_DETACH || (reason == DLL_PROCESS_DETACH && !reserved)) {
		give_back(TlsGetValue(response_slot));
		TlsSetValue(response_slot, NULL);
	}
	return TRUE;
}

void remember_response(DWORD error, const char *text, SIZE_T length)
{
	struct response *response = take(sizeof *response + length);
	if (!response)
		return;
	response->error = error;
	response->length = length;
	memcpy(response->text, text, length);
	give_back(TlsGetValue(response_slot));
	TlsSetValue(response_slot, response);
}

static BOOL last_response(DWORD *error, void *buffer, DWORD *size, BOOL wide)
{
	const struct response *response = TlsGetValue(response_slot);
	WCHAR *text;
	BOOL given;
	if (!error || !size)
		return fail(ERROR_INVALID_PARAMETER);
	*error = response ? response->error : 0;
	text = widen(response ? response->text : "");
	if (!text)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	given = give_text(text, buffer, size, wide, TRUE);
	give_back(text);
	return given;
}

BOOL WINAPI InternetGetLastResponseInfoA(DWORD *error, LPSTR buffer, DWORD *size) { return last_response(error, buffer, size, FALSE); }
BOOL WINAPI InternetGetLastResponseInfoW(DWORD *error, LPWSTR buffer, DWORD *size) { return last_response(error, buffer, size, TRUE); }

/* A new handle, counted once for the table and once for the caller. */
struct handle *make_handle(DWORD kind, struct handle *parent, DWORD flags, DWORD_PTR context)
{
	struct handle *handle = take(sizeof *handle);
	DWORD index;
	if (!handle)
		return NULL;
	handle->references = 2;
	handle->kind = kind;
	handle->flags = flags;
	handle->context = context;
	handle->connect_timeout = 60000;
	handle->send_timeout = handle->receive_timeout = 30000;
	handle->file = handle->source = INVALID_HANDLE_VALUE;
	InitializeCriticalSection(&handle->lock);
	if (parent) {
		InterlockedIncrement(&parent->references);
		handle->parent = parent;
		handle->callback = parent->callback;
		handle->wide_callback = parent->wide_callback;
		handle->connect_timeout = parent->connect_timeout;
		handle->send_timeout = parent->send_timeout;
		handle->receive_timeout = parent->receive_timeout;
		handle->decode = parent->decode;
	}
	EnterCriticalSection(&table_lock);
	for (index = 0; index < table_room && table[index]; ++index)
		;
	if (index == table_room) {
		const DWORD room = table_room ? table_room * 2 : 64;
		struct handle **grown = take(room * sizeof *grown);
		if (grown) {
			if (table)
				memcpy(grown, table, table_room * sizeof *grown);
			give_back(table);
			table = grown;
			table_room = room;
		}
	}
	if (index < table_room) {
		table[index] = handle;
		handle->name = (HINTERNET)(ULONG_PTR)(FIRST_NAME + index * 4);
	}
	LeaveCriticalSection(&table_lock);
	if (!handle->name) {
		if (parent)
			InterlockedDecrement(&parent->references);
		DeleteCriticalSection(&handle->lock);
		give_back(handle);
		return NULL;
	}
	return handle;
}

/* The handle a name stands for, counted; of the given kind unless that is zero. */
struct handle *hold(HINTERNET name, DWORD kind)
{
	const DWORD index = (DWORD)(((ULONG_PTR)name - FIRST_NAME) / 4);
	struct handle *found = NULL;
	EnterCriticalSection(&table_lock);
	if ((ULONG_PTR)name >= FIRST_NAME && !(((ULONG_PTR)name - FIRST_NAME) & 3) && index < table_room)
		found = table[index];
	if (found && (!kind || found->kind == kind))
		InterlockedIncrement(&found->references);
	LeaveCriticalSection(&table_lock);
	if (!found) {
		SetLastError(ERROR_INVALID_HANDLE);
	} else if (kind && found->kind != kind) {
		SetLastError(ERROR_INTERNET_INCORRECT_HANDLE_TYPE);
		found = NULL;
	}
	return found;
}

void release(struct handle *handle)
{
	struct handle *parent;
	if (!handle || InterlockedDecrement(&handle->references))
		return;
	notify(handle, INTERNET_STATUS_HANDLE_CLOSING, &handle->name, sizeof handle->name);
	end_request(handle);
	ftp_release(handle);
	close_line(handle->line);
	clear_headers(&handle->sent);
	clear_headers(&handle->answered);
	clear_bytes(&handle->upload);
	give_back(handle->user);
	give_back(handle->password);
	give_back(handle->agent);
	give_back(handle->proxy);
	give_back(handle->bypass);
	give_back(handle->host);
	give_back(handle->verb);
	give_back(handle->path);
	give_back(handle->status_text);
	give_back(handle->version);
	give_back(handle->file_name);
	DeleteCriticalSection(&handle->lock);
	parent = handle->parent;
	give_back(handle);
	release(parent);
}

static BOOL unname(struct handle *handle)
{
	const DWORD own = (DWORD)(((ULONG_PTR)handle->name - FIRST_NAME) / 4);
	BOOL named;
	EnterCriticalSection(&table_lock);
	named = table[own] == handle;
	if (named)
		table[own] = NULL;
	LeaveCriticalSection(&table_lock);
	return named;
}

/* Leaves a handle to what was opened on it, with which it goes. */
void forget_name(struct handle *handle)
{
	if (unname(handle))
		release(handle);
}

static BOOL opened_on(const struct handle *handle, const struct handle *ancestor)
{
	while (handle->parent && handle->parent != ancestor)
		handle = handle->parent;
	return handle->parent != NULL;
}

/* Takes the name of a handle away, after those of what was opened on it, and ends the exchange it waits for. */
void close_handle(struct handle *handle)
{
	for (;;) {
		struct handle *child = NULL;
		EnterCriticalSection(&table_lock);
		for (DWORD index = 0; index < table_room && !child; ++index)
			if (table[index] && opened_on(table[index], handle)) {
				child = table[index];
				InterlockedIncrement(&child->references);
			}
		LeaveCriticalSection(&table_lock);
		if (!child)
			break;
		close_handle(child);
		release(child);
	}
	if (!unname(handle))
		return;
	InterlockedExchange(&handle->closed, TRUE);
	/* An operation in progress on another thread ends with this; one that is not finds nothing to end. */
	EnterCriticalSection(&handle->lock);
	if (handle->wire)
		abort_wire(handle->wire);
	ftp_abort(handle);
	LeaveCriticalSection(&handle->lock);
	release(handle);
}

BOOL WINAPI InternetCloseHandle(HINTERNET name)
{
	struct handle *handle = hold(name, 0);
	if (!handle)
		return FALSE;
	close_handle(handle);
	release(handle);
	return TRUE;
}

struct handle *session_of(struct handle *handle)
{
	while (handle->parent)
		handle = handle->parent;
	return handle;
}

/* ---- notifications ---- */

void notify(struct handle *handle, DWORD status, void *information, DWORD size)
{
	if (handle->callback && handle->context)
		handle->callback(handle->name, handle->context, status, information, size);
}

/* A notification with a text, in the character set of the function that set the callback. */
void notify_text(struct handle *handle, DWORD status, const WCHAR *text)
{
	if (!handle->callback || !handle->context)
		return;
	if (handle->wide_callback) {
		notify(handle, status, (void *)text, (lstrlenW(text) + 1) * sizeof(WCHAR));
	} else {
		char *ansi = narrow(text);
		if (ansi)
			notify(handle, status, ansi, lstrlenA(ansi) + 1);
		give_back(ansi);
	}
}

void complete(struct handle *handle, DWORD_PTR result, DWORD error)
{
	INTERNET_ASYNC_RESULT answer;
	answer.dwResult = result;
	answer.dwError = error;
	notify(handle, INTERNET_STATUS_REQUEST_COMPLETE, &answer, sizeof answer);
}

static INTERNET_STATUS_CALLBACK set_callback(HINTERNET name, INTERNET_STATUS_CALLBACK callback, BOOL wide)
{
	struct handle *handle = hold(name, 0);
	INTERNET_STATUS_CALLBACK before;
	if (!handle)
		return INTERNET_INVALID_STATUS_CALLBACK;
	before = handle->callback;
	handle->callback = callback;
	handle->wide_callback = wide;
	release(handle);
	return before;
}

INTERNET_STATUS_CALLBACK WINAPI InternetSetStatusCallbackW(HINTERNET name, INTERNET_STATUS_CALLBACK callback) { return set_callback(name, callback, TRUE); }
INTERNET_STATUS_CALLBACK WINAPI InternetSetStatusCallbackA(HINTERNET name, INTERNET_STATUS_CALLBACK callback) { return set_callback(name, callback, FALSE); }
INTERNET_STATUS_CALLBACK WINAPI InternetSetStatusCallback(HINTERNET name, INTERNET_STATUS_CALLBACK callback) { return set_callback(name, callback, FALSE); }

/* ---- the asynchronous mode ---- */

/* Whether an operation goes on after its function returned: in a session opened for that, unless the program gave no context value, which
 * asks for an operation without notifications. */
BOOL runs_later(struct handle *handle, DWORD_PTR context)
{
	return (session_of(handle)->flags & INTERNET_FLAG_ASYNC) && context && handle->callback;
}

static DWORD WINAPI work(void *argument)
{
	struct handle *handle = argument;
	for (;;) {
		struct task *task;
		EnterCriticalSection(&handle->lock);
		task = handle->first;
		if (task)
			handle->first = task->next;
		else
			handle->working = FALSE;
		LeaveCriticalSection(&handle->lock);
		if (!task)
			break;
		task->run(task);
		give_back(task);
	}
	release(handle);
	return 0;
}

/* Leaves a task to a thread of the pool. The caller answers its program FALSE with the error set here. */
BOOL run_later(struct handle *handle, struct task *task, void (*run)(struct task *))
{
	BOOL start;
	task->next = NULL;
	task->handle = handle;
	task->run = run;
	EnterCriticalSection(&handle->lock);
	if (handle->first)
		handle->last->next = task;
	else
		handle->first = task;
	handle->last = task;
	start = !handle->working;
	handle->working = TRUE;
	LeaveCriticalSection(&handle->lock);
	if (start) {
		InterlockedIncrement(&handle->references);
		if (!QueueUserWorkItem(work, handle, WT_EXECUTELONGFUNCTION))
			work(handle);
	}
	return fail(ERROR_IO_PENDING);
}

/* ---- sessions and connections ---- */

HINTERNET WINAPI InternetOpenW(LPCWSTR agent, DWORD access, LPCWSTR proxy, LPCWSTR bypass, DWORD flags)
{
	struct handle *session;
	HINTERNET name;
	if (access == INTERNET_OPEN_TYPE_PROXY && (!proxy || !proxy[0]))
		return (void *)(ULONG_PTR)fail(ERROR_INVALID_PARAMETER);
	session = make_handle(INTERNET_HANDLE_TYPE_INTERNET, NULL, flags, 0);
	if (!session)
		return (void *)(ULONG_PTR)fail(ERROR_NOT_ENOUGH_MEMORY);
	session->agent = copy_text(agent ? agent : L"");
	session->access = access;
	session->proxy = copy_text(proxy);
	session->bypass = copy_text(bypass);
	session->line = open_line(session->agent);
	name = session->name;
	release(session);
	SetLastError(ERROR_SUCCESS);
	return name;
}

HINTERNET WINAPI InternetOpenA(LPCSTR agent, DWORD access, LPCSTR proxy, LPCSTR bypass, DWORD flags)
{
	WCHAR *wide_agent = widen(agent), *wide_proxy = widen(proxy), *wide_bypass = widen(bypass);
	const HINTERNET name = InternetOpenW(wide_agent, access, wide_proxy, wide_bypass, flags);
	give_back(wide_agent);
	give_back(wide_proxy);
	give_back(wide_bypass);
	return name;
}

/* Tells how the server of a connection is found and reached, once for each connection. */
void announce(struct handle *handle, struct handle *connection)
{
	ADDRINFOW hints = {0}, *found = NULL;
	WCHAR address[64];
	DWORD size = ARRAYSIZE(address);
	if (!handle->callback || !handle->context || connection->announced)
		return;
	connection->announced = TRUE;
	notify_text(handle, INTERNET_STATUS_RESOLVING_NAME, connection->host);
	hints.ai_socktype = SOCK_STREAM;
	if (GetAddrInfoW(connection->host, NULL, &hints, &found) || !found)
		return;
	if (!WSAAddressToStringW(found->ai_addr, (DWORD)found->ai_addrlen, NULL, address, &size)) {
		notify_text(handle, INTERNET_STATUS_NAME_RESOLVED, address);
		notify_text(handle, INTERNET_STATUS_CONNECTING_TO_SERVER, address);
		notify_text(handle, INTERNET_STATUS_CONNECTED_TO_SERVER, address);
	}
	FreeAddrInfoW(found);
}

/* Reaching an FTP server, whose session starts with the connection. */
static void connect_later(struct task *task)
{
	const DWORD error = ftp_connect(task->handle);
	complete(task->handle, error ? 0 : (DWORD_PTR)task->handle->name, error);
}

HINTERNET WINAPI InternetConnectW(HINTERNET parent, LPCWSTR server, INTERNET_PORT port, LPCWSTR user, LPCWSTR password, DWORD service, DWORD flags,
	DWORD_PTR context)
{
	struct handle *session, *connection;
	HINTERNET name = NULL;
	DWORD kind, error = 0;
	if (service == INTERNET_SERVICE_HTTP)
		kind = INTERNET_HANDLE_TYPE_CONNECT_HTTP;
	else if (service == INTERNET_SERVICE_FTP)
		kind = INTERNET_HANDLE_TYPE_CONNECT_FTP;
	else
		return (void *)(ULONG_PTR)fail(ERROR_INVALID_PARAMETER);
	if (!server || !server[0])
		return (void *)(ULONG_PTR)fail(ERROR_INVALID_PARAMETER);
	session = hold(parent, INTERNET_HANDLE_TYPE_INTERNET);
	if (!session)
		return NULL;
	connection = make_handle(kind, session, flags, context);
	release(session);
	if (!connection)
		return (void *)(ULONG_PTR)fail(ERROR_NOT_ENOUGH_MEMORY);
	connection->host = copy_text(server);
	connection->port = port;
	connection->service = service;
	connection->user = copy_text(user);
	connection->password = copy_text(password);
	notify(connection, INTERNET_STATUS_HANDLE_CREATED, &connection->name, sizeof connection->name);
	if (service == INTERNET_SERVICE_FTP) {
		if (runs_later(connection, context)) {
			struct task *task = take(sizeof *task);
			if (task)
				run_later(connection, task, connect_later);
			error = task ? ERROR_IO_PENDING : ERROR_NOT_ENOUGH_MEMORY;
			if (!task)
				close_handle(connection);
			release(connection);
			SetLastError(error);
			return NULL;
		}
		error = ftp_connect(connection);
	}
	if (error)
		close_handle(connection);
	else
		name = connection->name;
	release(connection);
	SetLastError(error);
	return name;
}

HINTERNET WINAPI InternetConnectA(HINTERNET parent, LPCSTR server, INTERNET_PORT port, LPCSTR user, LPCSTR password, DWORD service, DWORD flags,
	DWORD_PTR context)
{
	WCHAR *wide_server = widen(server), *wide_user = widen(user), *wide_password = widen(password);
	const HINTERNET name = InternetConnectW(parent, wide_server, port, wide_user, wide_password, service, flags, context);
	const DWORD error = GetLastError();
	give_back(wide_server);
	give_back(wide_user);
	give_back(wide_password);
	SetLastError(error);
	return name;
}
