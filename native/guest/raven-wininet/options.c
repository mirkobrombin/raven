/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* The options of handles, and those without a handle that count for the process or the user. */

static DWORD connections_per_server = 6, connections_per_old_server = 6;
static LONG offline;

static BOOL give_block(const void *data, DWORD length, void *buffer, DWORD *size)
{
	if (!buffer || *size < length) {
		*size = length;
		return fail(ERROR_INSUFFICIENT_BUFFER);
	}
	memcpy(buffer, data, length);
	*size = length;
	return TRUE;
}

static BOOL give_number(DWORD value, void *buffer, DWORD *size) { return give_block(&value, sizeof value, buffer, size); }

/* The room of a text is counted in bytes, and one that was handed out in characters without the final zero. */
static BOOL give_option_text(const WCHAR *text, void *buffer, DWORD *size, BOOL wide)
{
	if (!give_text(text ? text : L"", buffer, size, wide, FALSE))
		return FALSE;
	if (wide)
		*size /= sizeof(WCHAR);
	return TRUE;
}

static BOOL is_http(const struct handle *handle) { return handle && handle->kind == INTERNET_HANDLE_TYPE_HTTP_REQUEST; }

static BOOL give_timestamps(struct handle *request, void *buffer, DWORD *size)
{
	INTERNET_CACHE_TIMESTAMPS times = {{0, 0}, {0, 0}};
	const WCHAR *text = find_header(&request->answered, L"Expires", 0);
	if (text)
		parse_time(text, &times.ftExpires);
	text = find_header(&request->answered, L"Last-Modified", 0);
	if (text)
		parse_time(text, &times.ftLastModified);
	return give_block(&times, sizeof times, buffer, size);
}

static BOOL give_url(struct handle *request, void *buffer, DWORD *size, BOOL wide)
{
	struct text url = {0};
	BOOL given;
	if (!request_url(request, &url))
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	given = give_option_text(url.data, buffer, size, wide);
	give_back(url.data);
	return given;
}

/* Options that only a request has. */
static BOOL query_request(struct handle *request, DWORD option, void *buffer, DWORD *size, BOOL wide)
{
	DWORD flags = 0;
	switch (option) {
	case INTERNET_OPTION_URL:
		return give_url(request, buffer, size, wide);
	case INTERNET_OPTION_DATAFILE_NAME:
		if (!request->file_name && request->status)
			open_data_file(request);
		return request->file_name ? give_option_text(request->file_name, buffer, size, wide) : fail(ERROR_INTERNET_ITEM_NOT_FOUND);
	case INTERNET_OPTION_SECURITY_FLAGS:
		if (request->flags & INTERNET_FLAG_SECURE)
			flags = SECURITY_FLAG_SECURE | (request->status ? SECURITY_FLAG_STRENGTH_STRONG : 0);
		return give_number(flags | request->security, buffer, size);
	case INTERNET_OPTION_SECURITY_KEY_BITNESS:
		return give_number(request->flags & INTERNET_FLAG_SECURE && request->status ? 128 : 0, buffer, size);
	case INTERNET_OPTION_REQUEST_FLAGS:
		if (request->source != INVALID_HANDLE_VALUE)
			flags |= INTERNET_REQFLAG_FROM_CACHE;
		if (request->status && !request->answered.count)
			flags |= INTERNET_REQFLAG_NO_HEADERS;
		return give_number(flags, buffer, size);
	case INTERNET_OPTION_CACHE_TIMESTAMPS:
		return give_timestamps(request, buffer, size);
	default:
		return fail(ERROR_INTERNET_INVALID_OPTION);
	}
}

static BOOL query(struct handle *handle, DWORD option, void *buffer, DWORD *size, BOOL wide)
{
	static const INTERNET_VERSION_INFO version = {1, 2};
	static const HTTP_VERSION_INFO protocol = {1, 1};
	DWORD error = 0, room = 0;
	switch (option) {
	case INTERNET_OPTION_VERSION:
		return give_block(&version, sizeof version, buffer, size);
	case INTERNET_OPTION_HTTP_VERSION:
		return give_block(&protocol, sizeof protocol, buffer, size);
	case INTERNET_OPTION_CONNECTED_STATE:
		return give_number(offline ? INTERNET_STATE_DISCONNECTED_BY_USER : INTERNET_STATE_CONNECTED, buffer, size);
	case INTERNET_OPTION_OFFLINE_MODE:
		return give_number(offline != 0, buffer, size);
	case INTERNET_OPTION_MAX_CONNS_PER_SERVER:
		return give_number(connections_per_server, buffer, size);
	case INTERNET_OPTION_MAX_CONNS_PER_1_0_SERVER:
		return give_number(connections_per_old_server, buffer, size);
	case INTERNET_OPTION_PROXY:
		return give_proxy(handle ? session_of(handle) : NULL, buffer, size, wide);
	case INTERNET_OPTION_PER_CONNECTION_OPTION:
		if (*size < sizeof(INTERNET_PER_CONN_OPTION_LISTW)) {
			*size = sizeof(INTERNET_PER_CONN_OPTION_LISTW);
			return fail(ERROR_INSUFFICIENT_BUFFER);
		}
		return connection_options(buffer, FALSE, wide);
	case INTERNET_OPTION_EXTENDED_ERROR:
		InternetGetLastResponseInfoW(&error, NULL, &room);
		return give_number(error, buffer, size);
	case INTERNET_OPTION_CONNECT_RETRIES:
		return give_number(5, buffer, size);
	case INTERNET_OPTION_CONNECT_TIMEOUT:
		return give_number(handle ? handle->connect_timeout : 60000, buffer, size);
	case INTERNET_OPTION_SEND_TIMEOUT:
	case INTERNET_OPTION_DATA_SEND_TIMEOUT:
		return give_number(handle ? handle->send_timeout : 30000, buffer, size);
	case INTERNET_OPTION_RECEIVE_TIMEOUT:
	case INTERNET_OPTION_DATA_RECEIVE_TIMEOUT:
		return give_number(handle ? handle->receive_timeout : 30000, buffer, size);
	}
	if (!handle)
		return fail(ERROR_INTERNET_INCORRECT_HANDLE_TYPE);
	switch (option) {
	case INTERNET_OPTION_HANDLE_TYPE:
		return give_number(handle->kind, buffer, size);
	case INTERNET_OPTION_PARENT_HANDLE:
		return give_block(handle->parent ? &handle->parent->name : &(HINTERNET){NULL}, sizeof(HINTERNET), buffer, size);
	case INTERNET_OPTION_CONTEXT_VALUE:
		return give_block(&handle->context, sizeof handle->context, buffer, size);
	case INTERNET_OPTION_CALLBACK:
		return give_block(&handle->callback, sizeof handle->callback, buffer, size);
	case INTERNET_OPTION_READ_BUFFER_SIZE:
	case INTERNET_OPTION_WRITE_BUFFER_SIZE:
		return give_number(4096, buffer, size);
	case INTERNET_OPTION_USER_AGENT:
		return give_option_text(session_of(handle)->agent, buffer, size, wide);
	case INTERNET_OPTION_USERNAME:
		return give_option_text(handle->user || !handle->parent ? handle->user : handle->parent->user, buffer, size, wide);
	case INTERNET_OPTION_PASSWORD:
		return give_option_text(handle->password || !handle->parent ? handle->password : handle->parent->password, buffer, size, wide);
	case INTERNET_OPTION_PROXY_USERNAME:
		return give_option_text(session_of(handle)->user, buffer, size, wide);
	case INTERNET_OPTION_PROXY_PASSWORD:
		return give_option_text(session_of(handle)->password, buffer, size, wide);
	}
	return is_http(handle) ? query_request(handle, option, buffer, size, wide) : fail(ERROR_INTERNET_INCORRECT_HANDLE_TYPE);
}

static BOOL query_named(HINTERNET name, DWORD option, void *buffer, DWORD *size, BOOL wide)
{
	struct handle *handle = NULL;
	BOOL given;
	DWORD error;
	if (!size)
		return fail(ERROR_INVALID_PARAMETER);
	if (name && !(handle = hold(name, 0)))
		return FALSE;
	given = query(handle, option, buffer, size, wide);
	error = GetLastError();
	release(handle);
	SetLastError(given ? ERROR_SUCCESS : error);
	return given;
}

BOOL WINAPI InternetQueryOptionW(HINTERNET name, DWORD option, LPVOID buffer, DWORD *size) { return query_named(name, option, buffer, size, TRUE); }
BOOL WINAPI InternetQueryOptionA(HINTERNET name, DWORD option, LPVOID buffer, DWORD *size) { return query_named(name, option, buffer, size, FALSE); }

/* ---- setting ---- */

static BOOL replace_text(WCHAR **place, const void *buffer, DWORD size, BOOL wide)
{
	WCHAR *text = !buffer ? copy_text(L"") : wide ? copy_part(buffer, size) : widen_part(buffer, size);
	if (!text)
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	give_back(*place);
	*place = text;
	return TRUE;
}

static BOOL set(struct handle *handle, DWORD option, const void *buffer, DWORD size, BOOL wide)
{
	const DWORD number = buffer && size >= sizeof(DWORD) ? *(const DWORD *)buffer : 0;
	const BOOL numeric = buffer && size == sizeof(DWORD);
	switch (option) {
	/* Settings are read when they are used, and connections are not kept for later, so there is nothing to renew. */
	case INTERNET_OPTION_SETTINGS_CHANGED:
	case INTERNET_OPTION_REFRESH:
	case INTERNET_OPTION_PROXY_SETTINGS_CHANGED:
	case INTERNET_OPTION_RESET_URLCACHE_SESSION:
	case INTERNET_OPTION_IGNORE_OFFLINE:
	case INTERNET_OPTION_SUPPRESS_BEHAVIOR:
	case INTERNET_OPTION_DISABLE_AUTODIAL:
	case INTERNET_OPTION_CODEPAGE:
	case INTERNET_OPTION_CODEPAGE_PATH:
	case INTERNET_OPTION_CODEPAGE_EXTRA:
	case INTERNET_OPTION_IDN:
	case INTERNET_OPTION_ERROR_MASK:
	case INTERNET_OPTION_POLICY:
	case INTERNET_OPTION_CONNECT_RETRIES:
	case INTERNET_OPTION_CONNECT_BACKOFF:
	case INTERNET_OPTION_READ_BUFFER_SIZE:
	case INTERNET_OPTION_WRITE_BUFFER_SIZE:
	case INTERNET_OPTION_ENABLE_HTTP_PROTOCOL:
	case INTERNET_OPTION_HTTP_VERSION:
		return TRUE;
	case INTERNET_OPTION_END_BROWSER_SESSION:
		end_cookie_session();
		return TRUE;
	case INTERNET_OPTION_CONNECTED_STATE:
		if (!buffer || size < sizeof(DWORD))
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		InterlockedExchange(&offline, (number & (INTERNET_STATE_DISCONNECTED | INTERNET_STATE_DISCONNECTED_BY_USER)) != 0);
		return TRUE;
	case INTERNET_OPTION_MAX_CONNS_PER_SERVER:
	case INTERNET_OPTION_MAX_CONNS_PER_1_0_SERVER:
		if (!numeric)
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		if (!number)
			return fail(ERROR_INVALID_PARAMETER);
		*(option == INTERNET_OPTION_MAX_CONNS_PER_SERVER ? &connections_per_server : &connections_per_old_server) = number;
		return TRUE;
	case INTERNET_OPTION_PROXY:
		if (!buffer || size < sizeof(INTERNET_PROXY_INFO))
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		return take_proxy(handle ? session_of(handle) : NULL, buffer, wide);
	case INTERNET_OPTION_PER_CONNECTION_OPTION:
		if (size < sizeof(INTERNET_PER_CONN_OPTION_LISTW))
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		return connection_options((void *)buffer, TRUE, wide);
	}
	if (!handle)
		return fail(ERROR_INTERNET_INCORRECT_HANDLE_TYPE);
	switch (option) {
	case INTERNET_OPTION_CONNECT_TIMEOUT:
	case INTERNET_OPTION_SEND_TIMEOUT:
	case INTERNET_OPTION_DATA_SEND_TIMEOUT:
	case INTERNET_OPTION_RECEIVE_TIMEOUT:
	case INTERNET_OPTION_DATA_RECEIVE_TIMEOUT:
		if (!numeric)
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		*(option == INTERNET_OPTION_CONNECT_TIMEOUT ? &handle->connect_timeout :
			option == INTERNET_OPTION_SEND_TIMEOUT || option == INTERNET_OPTION_DATA_SEND_TIMEOUT ? &handle->send_timeout : &handle->receive_timeout) = number;
		return TRUE;
	case INTERNET_OPTION_HTTP_DECODING:
		if (!numeric)
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		handle->decode = number != 0;
		return TRUE;
	case INTERNET_OPTION_CONTEXT_VALUE:
		if (size != sizeof handle->context || !buffer)
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		memcpy(&handle->context, buffer, sizeof handle->context);
		return TRUE;
	case INTERNET_OPTION_USER_AGENT:
		return replace_text(&session_of(handle)->agent, buffer, size, wide);
	case INTERNET_OPTION_USERNAME:
		return replace_text(&handle->user, buffer, size, wide);
	case INTERNET_OPTION_PASSWORD:
		return replace_text(&handle->password, buffer, size, wide);
	case INTERNET_OPTION_PROXY_USERNAME:
		return replace_text(&session_of(handle)->user, buffer, size, wide);
	case INTERNET_OPTION_PROXY_PASSWORD:
		return replace_text(&session_of(handle)->password, buffer, size, wide);
	case INTERNET_OPTION_SECURITY_FLAGS:
		if (!numeric)
			return fail(ERROR_INTERNET_BAD_OPTION_LENGTH);
		if (!is_http(handle))
			return fail(ERROR_INTERNET_INCORRECT_HANDLE_TYPE);
		handle->security = number & (SECURITY_FLAG_IGNORE_REVOCATION | SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_WRONG_USAGE |
			SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID);
		return TRUE;
	case INTERNET_OPTION_SECONDARY_CACHE_KEY:
	case INTERNET_OPTION_REQUEST_PRIORITY:
	case INTERNET_OPTION_CLIENT_CERT_CONTEXT:
		return is_http(handle) && option != INTERNET_OPTION_CLIENT_CERT_CONTEXT ? TRUE : fail(ERROR_INTERNET_INVALID_OPERATION);
	default:
		return fail(ERROR_INTERNET_INVALID_OPTION);
	}
}

static BOOL set_named(HINTERNET name, DWORD option, const void *buffer, DWORD size, DWORD flags, BOOL wide)
{
	struct handle *handle = NULL;
	BOOL done;
	DWORD error;
	if (flags & ~ISO_VALID_FLAGS)
		return fail(ERROR_INVALID_PARAMETER);
	if (name && !(handle = hold(name, 0)))
		return FALSE;
	done = set(handle, option, buffer, size, wide);
	error = GetLastError();
	release(handle);
	SetLastError(done ? ERROR_SUCCESS : error);
	return done;
}

BOOL WINAPI InternetSetOptionW(HINTERNET name, DWORD option, LPVOID buffer, DWORD size) { return set_named(name, option, buffer, size, 0, TRUE); }
BOOL WINAPI InternetSetOptionA(HINTERNET name, DWORD option, LPVOID buffer, DWORD size) { return set_named(name, option, buffer, size, 0, FALSE); }

BOOL WINAPI InternetSetOptionExW(HINTERNET name, DWORD option, LPVOID buffer, DWORD size, DWORD flags)
{
	return set_named(name, option, buffer, size, flags, TRUE);
}

BOOL WINAPI InternetSetOptionExA(HINTERNET name, DWORD option, LPVOID buffer, DWORD size, DWORD flags)
{
	return set_named(name, option, buffer, size, flags, FALSE);
}
