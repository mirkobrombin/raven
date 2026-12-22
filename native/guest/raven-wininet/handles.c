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
