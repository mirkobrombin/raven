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
