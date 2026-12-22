/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* HTTP requests: the exchange with the server, with the cookies, credentials and redirects that WinINet sees to itself. */

#define REPLACE (HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE)

BOOL request_url(struct handle *request, struct text *url)
{
	const BOOL secure = (request->flags & INTERNET_FLAG_SECURE) != 0;
	add_text(url, secure ? L"https://" : L"http://");
	add_text(url, request->host);
	if (request->port != (secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT)) {
		add_text(url, L":");
		add_number(url, request->port);
	}
	return add_text(url, request->path);
}

/* Closes the way to the server and what the answer was kept in. */
void end_request(struct handle *request)
{
	void *wire;
	EnterCriticalSection(&request->lock);
	wire = request->wire;
	request->wire = NULL;
	LeaveCriticalSection(&request->lock);
	close_wire(wire);
	if (request->file != INVALID_HANDLE_VALUE)
		CloseHandle(request->file);
	if (request->source != INVALID_HANDLE_VALUE)
		CloseHandle(request->source);
	request->file = request->source = INVALID_HANDLE_VALUE;
}

static BOOL path_part(const WCHAR *path, WCHAR *out, DWORD room)
{
	DWORD length = 0;
	while (path[length] && path[length] != L'?' && length + 1 < room) {
		out[length] = path[length];
		++length;
	}
	out[length] = 0;
	return TRUE;
}

/* Sends the request once and waits for the first line and headers of the answer. */
static DWORD exchange(struct handle *request, const WCHAR *extra, const void *body, DWORD size, WCHAR **head)
{
	const BOOL secure = (request->flags & INTERNET_FLAG_SECURE) != 0;
	struct wire_request wire = {0};
	struct text lines = {0};
	WCHAR path[INTERNET_MAX_PATH_LENGTH], *cookies = NULL, *proxy;
	BOOL cookie_sent = FALSE;
	DWORD error;
	path_part(request->path, path, ARRAYSIZE(path));
	if (!(request->flags & INTERNET_FLAG_NO_COOKIES))
		cookies = cookies_for(request->host, path, secure, TRUE, NULL);
	for (DWORD index = 0; index < request->sent.count; ++index) {
		const struct header *header = &request->sent.list[index];
		/* The length is that of the body as it is sent. */
		if (!lstrcmpiW(header->name, L"Content-Length") || !lstrcmpiW(header->name, L"Transfer-Encoding"))
			continue;
		add_text(&lines, header->name);
		add_text(&lines, L": ");
		add_text(&lines, header->value);
		if (cookies && !cookie_sent && !lstrcmpiW(header->name, L"Cookie")) {
			add_text(&lines, L"; ");
			add_text(&lines, cookies);
			cookie_sent = TRUE;
		}
		add_text(&lines, L"\r\n");
	}
	if (cookies && !cookie_sent) {
		add_text(&lines, L"Cookie: ");
		add_text(&lines, cookies);
		add_text(&lines, L"\r\n");
	}
	add_text(&lines, extra);
	give_back(cookies);
	proxy = proxy_for(request);
	wire.host = request->host;
	wire.port = request->port;
	wire.verb = request->verb;
	wire.path = request->path;
	wire.headers = lines.data ? lines.data : L"";
	wire.secure = secure;
	wire.decode = request->decode;
	wire.security = request->security;
	wire.connect_timeout = request->connect_timeout;
	wire.send_timeout = request->send_timeout;
	wire.receive_timeout = request->receive_timeout;
	wire.proxy = proxy;
	wire.body = body;
	wire.size = size;
	announce(request, request->parent);
	notify(request, INTERNET_STATUS_SENDING_REQUEST, NULL, 0);
	error = request->closed ? ERROR_INTERNET_OPERATION_CANCELLED : send_wire(session_of(request)->line, &wire, &request->wire);
	give_back(lines.data);
	give_back(proxy);
	if (!error) {
		DWORD sent = (DWORD)lines.length + size, received;
		notify(request, INTERNET_STATUS_REQUEST_SENT, &sent, sizeof sent);
		notify(request, INTERNET_STATUS_RECEIVING_RESPONSE, NULL, 0);
		error = answer_wire(request->wire, head);
		received = error ? 0 : lstrlenW(*head);
		if (!error)
			notify(request, INTERNET_STATUS_RESPONSE_RECEIVED, &received, sizeof received);
	}
	return request->closed ? ERROR_INTERNET_OPERATION_CANCELLED : error;
}

/* Takes the answer's first line and headers apart. */
static BOOL read_head(struct handle *request, const WCHAR *head)
{
	const WCHAR *space = find_character(head, L' '), *end = head;
	while (*end && *end != L'\r' && *end != L'\n')
		++end;
	clear_headers(&request->answered);
	give_back(request->version);
	give_back(request->status_text);
	request->version = copy_part(head, space && space < end ? space - head : end - head);
	request->status = space && space < end ? (DWORD)read_number(space + 1) : 0;
	space = space && space < end ? find_character(space + 1, L' ') : NULL;
	request->status_text = space && space < end ? copy_part(space + 1, end - space - 1) : copy_text(L"");
	while (*end == L'\r' || *end == L'\n')
		++end;
	put_lines(&request->answered, end, lstrlenW(end), HTTP_ADDREQ_FLAG_ADD);
	return request->status != 0;
}

static void keep_cookies(struct handle *request)
{
	WCHAR path[INTERNET_MAX_PATH_LENGTH];
	const WCHAR *line;
	if (request->flags & INTERNET_FLAG_NO_COOKIES)
		return;
	path_part(request->path, path, ARRAYSIZE(path));
	for (DWORD index = 0; (line = find_header(&request->answered, L"Set-Cookie", index)); ++index)
		keep_cookie(request->host, path, line, INTERNET_COOKIE_HTTPONLY);
}

/* Answers the server's or the proxy's demand for credentials when there are any; true to send the request again. */
static BOOL authorize(struct handle *request, BOOL proxy)
{
	struct handle *const holder = proxy ? session_of(request) : request->user ? request : request->parent;
	const WCHAR *challenge;
	if (request->flags & INTERNET_FLAG_NO_AUTH)
		return FALSE;
	for (DWORD index = 0; (challenge = find_header(&request->answered, proxy ? L"Proxy-Authenticate" : L"WWW-Authenticate", index)); ++index) {
		WCHAR *value = authorization(request, challenge, holder->user, holder->password);
		if (value) {
			const BOOL put = put_header(&request->sent, proxy ? L"Proxy-Authorization" : L"Authorization", value, REPLACE);
			give_back(value);
			return put;
		}
	}
	return FALSE;
}

/* Points the request at the address of a Location header; false when there is none to follow. */
static BOOL follow(struct handle *request, DWORD *error)
{
	const WCHAR *location = find_header(&request->answered, L"Location", 0);
	struct text base = {0};
	WCHAR target[INTERNET_MAX_URL_LENGTH];
	DWORD size = ARRAYSIZE(target);
	struct url url;
	if (!location || !location[0])
		return FALSE;
	request_url(request, &base);
	if (!InternetCombineUrlW(base.data, location, target, &size, ICU_BROWSER_MODE)) {
		give_back(base.data);
		*error = ERROR_HTTP_REDIRECT_FAILED;
		return FALSE;
	}
	give_back(base.data);
	*error = split_url(target, &url);
	if (!*error && url.scheme != INTERNET_SCHEME_HTTP && url.scheme != INTERNET_SCHEME_HTTPS) {
		clear_url(&url);
		*error = ERROR_HTTP_REDIRECT_FAILED;
	}
	if (*error)
		return FALSE;
	notify_text(request, INTERNET_STATUS_REDIRECT, target);
	if (lstrcmpiW(request->host, url.host))
		put_header(&request->sent, L"Authorization", L"", REPLACE);
	put_header(&request->sent, L"Host", L"", REPLACE);
	give_back(request->host);
	give_back(request->path);
	request->host = url.host;
	request->path = escape_path(url.path);
	request->port = url.port;
	if (url.scheme == INTERNET_SCHEME_HTTPS)
		request->flags |= INTERNET_FLAG_SECURE;
	else
		request->flags &= ~INTERNET_FLAG_SECURE;
	/* A form that was sent is answered at another address, which is read. */
	if (request->status == HTTP_STATUS_REDIRECT_METHOD ||
		((request->status == HTTP_STATUS_MOVED || request->status == HTTP_STATUS_REDIRECT) && !lstrcmpiW(request->verb, L"POST"))) {
		give_back(request->verb);
		request->verb = copy_text(L"GET");
		put_header(&request->sent, L"Content-Type", L"", REPLACE);
	}
	give_back(url.user);
	give_back(url.password);
	give_back(url.path);
	return TRUE;
}

/* An answer the cache has, for a request that takes nothing else. */
static DWORD perform_from_cache(struct handle *request)
{
	struct text url = {0};
	INTERNET_CACHE_ENTRY_INFOW *entry;
	DWORD size = 0, error = 0;
	LARGE_INTEGER length;
	request_url(request, &url);
	GetUrlCacheEntryInfoW(url.data, NULL, &size);
	entry = take(size + sizeof *entry);
	if (!entry || !GetUrlCacheEntryInfoW(url.data, entry, &size)) {
		error = ERROR_FILE_NOT_FOUND;
	} else {
		request->source = CreateFileW(entry->lpszLocalFileName, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
		if (request->source == INVALID_HANDLE_VALUE || !GetFileSizeEx(request->source, &length)) {
			error = ERROR_FILE_NOT_FOUND;
		} else {
			read_head(request, entry->lpHeaderInfo && entry->lpHeaderInfo[0] ? entry->lpHeaderInfo : L"HTTP/1.1 200 OK\r\n");
			give_back(request->file_name);
			request->file_name = copy_text(entry->lpszLocalFileName);
			request->size = length.QuadPart;
			request->has_size = TRUE;
		}
	}
	give_back(entry);
	give_back(url.data);
	return error;
}

/* Sends the request and reads the head of the answer, following redirects and answering demands for credentials. */
DWORD perform(struct handle *request, const void *body, DWORD size)
{
	BOOL asked_server = FALSE, asked_proxy = FALSE;
	const WCHAR *length;
	DWORD error = 0;
	end_request(request);
	request->position = request->size = 0;
	request->complete = request->moved = request->has_size = FALSE;
	if (request->flags & INTERNET_FLAG_FROM_CACHE)
		return perform_from_cache(request);
	for (DWORD redirects = 0;; ++redirects) {
		WCHAR *head = NULL;
		error = exchange(request, NULL, body, size, &head);
		if (!error && !read_head(request, head))
			error = ERROR_HTTP_INVALID_SERVER_RESPONSE;
		give_back(head);
		if (error)
			break;
		keep_cookies(request);
		if ((request->status == HTTP_STATUS_DENIED && !asked_server) || (request->status == HTTP_STATUS_PROXY_AUTH_REQ && !asked_proxy)) {
			const BOOL proxy = request->status == HTTP_STATUS_PROXY_AUTH_REQ;
			*(proxy ? &asked_proxy : &asked_server) = TRUE;
			if (authorize(request, proxy)) {
				end_request(request);
				continue;
			}
		}
		if ((request->flags & INTERNET_FLAG_NO_AUTO_REDIRECT) || (request->status != HTTP_STATUS_MOVED && request->status != HTTP_STATUS_REDIRECT &&
			request->status != HTTP_STATUS_REDIRECT_METHOD && request->status != HTTP_STATUS_REDIRECT_KEEP_VERB && request->status != 308))
			break;
		if (redirects >= 10) {
			error = ERROR_HTTP_REDIRECT_FAILED;
			break;
		}
		if (!follow(request, &error))
			break;
		if (!lstrcmpiW(request->verb, L"GET"))
			size = 0;
		end_request(request);
	}
	if (error) {
		end_request(request);
		return error;
	}
	length = find_header(&request->answered, L"Content-Length", 0);
	if (length) {
		request->size = read_number(length);
		request->has_size = TRUE;
	}
	if (request->flags & INTERNET_FLAG_NEED_FILE)
		open_data_file(request);
	return 0;
}

/* ---- reading ---- */

/* The file that keeps the answer, for programs that take it from there. */
DWORD open_data_file(struct handle *request)
{
	const WCHAR *extension = NULL;
	WCHAR path[INTERNET_MAX_PATH_LENGTH], file[MAX_PATH];
	struct text url = {0};
	BOOL made;
	if (request->file != INVALID_HANDLE_VALUE || request->source != INVALID_HANDLE_VALUE)
		return 0;
	if (request->position)
		return ERROR_FILE_NOT_FOUND;
	path_part(request->path, path, ARRAYSIZE(path));
	for (const WCHAR *at = path; *at; ++at)
		extension = *at == L'/' ? NULL : *at == L'.' ? at + 1 : extension;
	request_url(request, &url);
	made = new_cache_file(url.data, extension && lstrlenW(extension) < 8 ? extension : NULL, file);
	give_back(url.data);
	if (!made)
		return GetLastError();
	request->file = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (request->file == INVALID_HANDLE_VALUE)
		return GetLastError();
	give_back(request->file_name);
	request->file_name = copy_text(file);
	return 0;
}

/* Notes a file that has the whole answer in the cache. */
static void commit_file(struct handle *request)
{
	FILETIME expires = {0}, modified = {0};
	struct text url = {0}, head = {0};
	const WCHAR *text, *extension = NULL;
	if (request->file == INVALID_HANDLE_VALUE)
		return;
	CloseHandle(request->file);
	request->file = INVALID_HANDLE_VALUE;
	if ((request->flags & INTERNET_FLAG_NO_CACHE_WRITE) || request->status != HTTP_STATUS_OK || lstrcmpiW(request->verb, L"GET"))
		return;
	if ((text = find_header(&request->answered, L"Expires", 0)))
		parse_time(text, &expires);
	if ((text = find_header(&request->answered, L"Last-Modified", 0)))
		parse_time(text, &modified);
	for (const WCHAR *at = request->file_name; *at; ++at)
		extension = *at == L'\\' ? NULL : *at == L'.' ? at + 1 : extension;
	add_text(&head, L"HTTP/1.1 200 OK\r\n");
	for (DWORD index = 0; index < request->answered.count; ++index)
		if (lstrcmpiW(request->answered.list[index].name, L"Set-Cookie")) {
			add_text(&head, request->answered.list[index].name);
			add_text(&head, L": ");
			add_text(&head, request->answered.list[index].value);
			add_text(&head, L"\r\n");
		}
	add_text(&head, L"\r\n");
	request_url(request, &url);
	CommitUrlCacheEntryW(url.data, request->file_name, expires, modified, NORMAL_CACHE_ENTRY, head.data, (DWORD)head.length, extension, NULL);
	give_back(url.data);
	give_back(head.data);
}

/* Reads from the server at a place InternetSetFilePointer moved to: the rest is asked for with a Range header, and what comes before it in an
 * answer that has everything all the same is skipped. */
static DWORD reopen(struct handle *request)
{
	struct text range = {0};
	WCHAR *head = NULL;
	const WCHAR *space;
	ULONGLONG skip = request->position;
	DWORD error, status;
	end_request(request);
	request->moved = request->complete = FALSE;
	if (request->has_size && request->position >= request->size) {
		request->complete = TRUE;
		return 0;
	}
	add_text(&range, L"Range: bytes=");
	add_number(&range, request->position);
	add_text(&range, L"-\r\n");
	error = exchange(request, range.data, NULL, 0, &head);
	give_back(range.data);
	if (error)
		return error;
	space = find_character(head, L' ');
	status = space ? (DWORD)read_number(space + 1) : 0;
	give_back(head);
	if (status == HTTP_STATUS_PARTIAL_CONTENT)
		return 0;
	if (status != HTTP_STATUS_OK) {
		request->complete = TRUE;
		return status == 416 ? 0 : ERROR_HTTP_INVALID_SERVER_RESPONSE;
	}
	while (skip) {
		BYTE dropped[4096];
		DWORD got = 0;
		error = read_wire(request->wire, dropped, skip < sizeof dropped ? (DWORD)skip : sizeof dropped, &got);
		if (error || !got) {
			request->complete = TRUE;
			return error;
		}
		skip -= got;
	}
	return 0;
}

/* Reads until the buffer is full or the answer ends, as InternetReadFile does. */
DWORD read_response(struct handle *request, void *buffer, DWORD size, DWORD *got)
{
	DWORD error = 0;
	*got = 0;
	if (request->kind == INTERNET_HANDLE_TYPE_FTP_FILE)
		return ftp_read(request, buffer, size, got);
	if (request->source != INVALID_HANDLE_VALUE) {
		if (!ReadFile(request->source, buffer, size, got, NULL))
			return GetLastError();
		request->position += *got;
		return 0;
	}
	if (request->moved && (error = reopen(request)))
		return error;
	if (!request->wire && !request->complete)
		return ERROR_INTERNET_INCORRECT_HANDLE_STATE;
	while (*got < size && !request->complete) {
		DWORD part = 0, written;
		error = read_wire(request->wire, (BYTE *)buffer + *got, size - *got, &part);
		if (error)
			break;
		if (!part) {
			request->complete = TRUE;
			commit_file(request);
		} else if (request->file != INVALID_HANDLE_VALUE) {
			WriteFile(request->file, (BYTE *)buffer + *got, part, &written, NULL);
		}
		*got += part;
	}
	request->position += *got;
	/* A program that knows the length may never read the end. */
	if (!error && !request->complete && !request->decode && request->has_size && request->position >= request->size && lstrcmpiW(request->verb, L"HEAD")) {
		request->complete = TRUE;
		commit_file(request);
	}
	if (request->closed)
		return ERROR_INTERNET_OPERATION_CANCELLED;
	return *got ? 0 : error;
}
