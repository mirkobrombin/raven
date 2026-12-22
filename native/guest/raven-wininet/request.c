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
