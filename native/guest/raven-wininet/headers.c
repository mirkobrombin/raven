/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* The numbers of HttpQueryInfo that name a header. */
static const WCHAR *const known_headers[] = {
	L"Mime-Version", L"Content-Type", L"Content-Transfer-Encoding", L"Content-ID", L"Content-Description", L"Content-Length", L"Content-Language",
	L"Allow", L"Public", L"Date", L"Expires", L"Last-Modified", L"Message-ID", L"URI", L"Derived-From", L"Cost", L"Link", L"Pragma", NULL, NULL, NULL,
	NULL, NULL, L"Connection", L"Accept", L"Accept-Charset", L"Accept-Encoding", L"Accept-Language", L"Authorization", L"Content-Encoding",
	L"Forwarded", L"From", L"If-Modified-Since", L"Location", L"Orig-URI", L"Referer", L"Retry-After", L"Server", L"Title", L"User-Agent",
	L"WWW-Authenticate", L"Proxy-Authenticate", L"Accept-Ranges", L"Set-Cookie", L"Cookie", NULL, L"Refresh", L"Content-Disposition", L"Age",
	L"Cache-Control", L"Content-Base", L"Content-Location", L"Content-MD5", L"Content-Range", L"ETag", L"Host", L"If-Match", L"If-None-Match",
	L"If-Range", L"If-Unmodified-Since", L"Max-Forwards", L"Proxy-Authorization", L"Range", L"Transfer-Encoding", L"Upgrade", L"Vary", L"Via",
	L"Warning", L"Expect", L"Proxy-Connection", L"Unless-Modified-Since",
};

void clear_headers(struct headers *headers)
{
	for (DWORD index = 0; index < headers->count; ++index) {
		give_back(headers->list[index].name);
		give_back(headers->list[index].value);
	}
	give_back(headers->list);
	memset(headers, 0, sizeof *headers);
}

const WCHAR *find_header(const struct headers *headers, const WCHAR *name, DWORD index)
{
	for (DWORD at = 0; at < headers->count; ++at)
		if (!lstrcmpiW(headers->list[at].name, name) && !index--)
			return headers->list[at].value;
	return NULL;
}

static void remove_header(struct headers *headers, DWORD at)
{
	give_back(headers->list[at].name);
	give_back(headers->list[at].value);
	--headers->count;
	memmove(headers->list + at, headers->list + at + 1, (headers->count - at) * sizeof *headers->list);
}

/* Adds a header as HTTP_ADDREQ_FLAG_* say: beside the ones of its name, in their place, joined to the first, or only when there is none. An
 * empty value in place of a header removes it. */
BOOL put_header(struct headers *headers, const WCHAR *name, const WCHAR *value, DWORD modifiers)
{
	DWORD first = 0;
	while (first < headers->count && lstrcmpiW(headers->list[first].name, name))
		++first;
	if (first < headers->count) {
		if (modifiers & HTTP_ADDREQ_FLAG_ADD_IF_NEW)
			return fail(ERROR_HTTP_HEADER_ALREADY_EXISTS);
		if (modifiers & (HTTP_ADDREQ_FLAG_COALESCE_WITH_COMMA | HTTP_ADDREQ_FLAG_COALESCE_WITH_SEMICOLON)) {
			struct text joined = {0};
			if (!add_text(&joined, headers->list[first].value) || !add_text(&joined, modifiers & HTTP_ADDREQ_FLAG_COALESCE_WITH_COMMA ? L", " : L"; ") ||
				!add_text(&joined, value))
				return fail(ERROR_NOT_ENOUGH_MEMORY);
			give_back(headers->list[first].value);
			headers->list[first].value = joined.data;
			return TRUE;
		}
		if (modifiers & HTTP_ADDREQ_FLAG_REPLACE)
			for (DWORD at = headers->count; at-- > first;)
				if (!lstrcmpiW(headers->list[at].name, name))
					remove_header(headers, at);
	} else if ((modifiers & HTTP_ADDREQ_FLAG_REPLACE) && !(modifiers & HTTP_ADDREQ_FLAG_ADD)) {
		return fail(ERROR_HTTP_HEADER_NOT_FOUND);
	}
	if (!value[0] && (modifiers & HTTP_ADDREQ_FLAG_REPLACE))
		return TRUE;
	if (headers->count == headers->room) {
		const DWORD room = headers->room ? headers->room * 2 : 16;
		struct header *grown = take(room * sizeof *grown);
		if (!grown)
			return fail(ERROR_NOT_ENOUGH_MEMORY);
		if (headers->list)
			memcpy(grown, headers->list, headers->count * sizeof *grown);
		give_back(headers->list);
		headers->list = grown;
		headers->room = room;
	}
	headers->list[headers->count].name = copy_text(name);
	headers->list[headers->count++].value = copy_text(value);
	return TRUE;
}

static BOOL is_blank(WCHAR character)
{
	return character == L' ' || character == L'\t' || character == L'\r' || character == L'\n';
}

/* Adds the headers of a text of lines. */
BOOL put_lines(struct headers *headers, const WCHAR *lines, SIZE_T length, DWORD modifiers)
{
	const WCHAR *const end = lines + length;
	BOOL result = TRUE;
	while (lines < end) {
		const WCHAR *line = lines, *stop = lines, *colon, *last, *value;
		WCHAR *name, *text;
		while (stop < end && *stop != L'\r' && *stop != L'\n')
			++stop;
		lines = stop;
		while (lines < end && (*lines == L'\r' || *lines == L'\n'))
			++lines;
		for (colon = line; colon < stop && *colon != L':'; ++colon)
			;
		if (colon == line || colon == stop) {
			if (stop > line)
				result = fail(ERROR_INVALID_PARAMETER);
			continue;
		}
		for (last = colon; last > line && is_blank(last[-1]); --last)
			;
		name = copy_part(line, last - line);
		for (value = colon + 1; value < stop && is_blank(*value); ++value)
			;
		while (stop > value && is_blank(stop[-1]))
			--stop;
		text = copy_part(value, stop - value);
		result = name && text && put_header(headers, name, text, modifiers) && result;
		give_back(name);
		give_back(text);
	}
	return result;
}

BOOL WINAPI HttpAddRequestHeadersW(HINTERNET name, LPCWSTR lines, DWORD length, DWORD modifiers)
{
	struct handle *request;
	BOOL result;
	if (!lines)
		return fail(ERROR_INVALID_PARAMETER);
	request = hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	if (!request)
		return FALSE;
	result = put_lines(&request->sent, lines, length == (DWORD)-1 ? (SIZE_T)lstrlenW(lines) : length, modifiers);
	release(request);
	return result;
}

BOOL WINAPI HttpAddRequestHeadersA(HINTERNET name, LPCSTR lines, DWORD length, DWORD modifiers)
{
	WCHAR *wide = widen_part(lines, length);
	const BOOL result = HttpAddRequestHeadersW(name, wide, (DWORD)-1, modifiers);
	give_back(wide);
	return result;
}

/* ---- HttpQueryInfo ---- */

/* All headers with their first line, each line ended by CRLF or by a zero. */
static WCHAR *raw_headers(struct handle *request, BOOL asked, BOOL lines)
{
	const struct headers *headers = asked ? &request->sent : &request->answered;
	const WCHAR *const end = lines ? L"\r\n" : L"\1";
	struct text text = {0};
	if (asked) {
		add_text(&text, request->verb);
		add_text(&text, L" ");
		add_text(&text, request->path);
		add_text(&text, L" HTTP/1.1");
	} else {
		add_text(&text, request->version);
		add_text(&text, L" ");
		add_number(&text, request->status);
		add_text(&text, L" ");
		add_text(&text, request->status_text);
	}
	add_text(&text, end);
	for (DWORD index = 0; index < headers->count; ++index) {
		add_text(&text, headers->list[index].name);
		add_text(&text, L": ");
		add_text(&text, headers->list[index].value);
		add_text(&text, end);
	}
	add_text(&text, end);
	return text.data;
}

static BOOL give_header(const WCHAR *text, DWORD level, void *buffer, DWORD *size, BOOL wide, BOOL zeros)
{
	const DWORD length = lstrlenW(text), unit = wide ? sizeof(WCHAR) : 1;
	if (level & HTTP_QUERY_FLAG_NUMBER) {
		if (!buffer || *size < sizeof(DWORD)) {
			*size = sizeof(DWORD);
			return fail(ERROR_INSUFFICIENT_BUFFER);
		}
		if (text[0] < L'0' || text[0] > L'9')
			return fail(ERROR_HTTP_INVALID_HEADER);
		*(DWORD *)buffer = (DWORD)read_number(text);
		*size = sizeof(DWORD);
		return TRUE;
	}
	if (level & HTTP_QUERY_FLAG_NUMBER64) {
		if (!buffer || *size < sizeof(ULONGLONG)) {
			*size = sizeof(ULONGLONG);
			return fail(ERROR_INSUFFICIENT_BUFFER);
		}
		*(ULONGLONG *)buffer = read_number(text);
		*size = sizeof(ULONGLONG);
		return TRUE;
	}
	if (level & HTTP_QUERY_FLAG_SYSTEMTIME) {
		FILETIME time;
		if (!buffer || *size < sizeof(SYSTEMTIME)) {
			*size = sizeof(SYSTEMTIME);
			return fail(ERROR_INSUFFICIENT_BUFFER);
		}
		if (!parse_time(text, &time))
			return fail(ERROR_HTTP_INVALID_HEADER);
		*size = sizeof(SYSTEMTIME);
		return FileTimeToSystemTime(&time, buffer);
	}
	if (!buffer || *size < (length + 1) * unit) {
		*size = (length + 1) * unit;
		return fail(ERROR_INSUFFICIENT_BUFFER);
	}
	for (DWORD index = 0; index <= length; ++index) {
		/* Header values are Latin-1 on the wire. */
		const WCHAR character = zeros && text[index] == 1 ? 0 : text[index];
		if (wide)
			((WCHAR *)buffer)[index] = character;
		else
			((char *)buffer)[index] = (char)character;
	}
	*size = length * unit;
	return TRUE;
}

static BOOL query_info(HINTERNET name, DWORD level, void *buffer, DWORD *size, DWORD *index, BOOL wide)
{
	const DWORD number = level & HTTP_QUERY_HEADER_MASK, skip = index ? *index : 0;
	const BOOL asked = (level & HTTP_QUERY_FLAG_REQUEST_HEADERS) != 0;
	const WCHAR *found = NULL, *wanted = NULL;
	WCHAR *made = NULL, *custom = NULL;
	struct handle *request;
	struct text digits = {0};
	BOOL result;
	if (!size)
		return fail(ERROR_INVALID_PARAMETER);
	request = hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST);
	if (!request)
		return FALSE;
	if (!asked && !request->status) {
		release(request);
		return fail(ERROR_INTERNET_INCORRECT_HANDLE_STATE);
	}
	if (number == HTTP_QUERY_RAW_HEADERS || number == HTTP_QUERY_RAW_HEADERS_CRLF) {
		found = made = raw_headers(request, asked, number == HTTP_QUERY_RAW_HEADERS_CRLF);
	} else if (number == HTTP_QUERY_STATUS_CODE) {
		add_number(&digits, request->status);
		found = made = digits.data;
	} else if (number == HTTP_QUERY_STATUS_TEXT) {
		found = request->status_text;
	} else if (number == HTTP_QUERY_VERSION) {
		found = asked ? L"HTTP/1.1" : request->version;
	} else if (number == HTTP_QUERY_REQUEST_METHOD) {
		found = request->verb;
	} else {
		if (number == HTTP_QUERY_CUSTOM && buffer)
			wanted = custom = wide ? copy_text(buffer) : widen(buffer);
		else if (number < ARRAYSIZE(known_headers))
			wanted = known_headers[number];
		if (wanted)
			found = find_header(asked ? &request->sent : &request->answered, wanted, skip);
		if (found && index)
			*index = skip + 1;
	}
	if (found)
		result = give_header(found, level, buffer, size, wide, number == HTTP_QUERY_RAW_HEADERS);
	else
		result = fail(ERROR_HTTP_HEADER_NOT_FOUND);
	give_back(made);
	give_back(custom);
	release(request);
	return result;
}

BOOL WINAPI HttpQueryInfoW(HINTERNET name, DWORD level, LPVOID buffer, DWORD *size, DWORD *index) { return query_info(name, level, buffer, size, index, TRUE); }
BOOL WINAPI HttpQueryInfoA(HINTERNET name, DWORD level, LPVOID buffer, DWORD *size, DWORD *index) { return query_info(name, level, buffer, size, index, FALSE); }
