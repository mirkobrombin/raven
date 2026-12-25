/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven winhttpcom component: the request itself, as scripts see it. */
#include "winhttpcom.h"

HRESULT refused(DWORD code) { return HRESULT_FROM_WIN32(code); }

WCHAR *copy_text(const WCHAR *text)
{
	const SIZE_T size = text ? ((SIZE_T)lstrlenW(text) + 1) * sizeof(WCHAR) : 0;
	WCHAR *const copy = size ? allocate(size) : NULL;
	if (copy)
		memcpy(copy, text, size);
	return copy;
}

static void replace_text(WCHAR **place, const WCHAR *text)
{
	release_memory(*place);
	*place = copy_text(text);
}

/* ---- opening ---- */

static HRESULT WINAPI request_SetProxy(http *self, HTTPREQUEST_PROXY_SETTING setting, VARIANT server, VARIANT bypass)
{
	if (setting != HTTPREQUEST_PROXYSETTING_DEFAULT && setting != HTTPREQUEST_PROXYSETTING_DIRECT && setting != HTTPREQUEST_PROXYSETTING_PROXY)
		return E_INVALIDARG;
	if (setting == HTTPREQUEST_PROXYSETTING_PROXY && server.vt != VT_BSTR)
		return E_INVALIDARG;
	self->proxy_kind = setting == HTTPREQUEST_PROXYSETTING_PROXY ? WINHTTP_ACCESS_TYPE_NAMED_PROXY : setting == HTTPREQUEST_PROXYSETTING_DIRECT ? WINHTTP_ACCESS_TYPE_NO_PROXY
		: WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
	replace_text(&self->proxy, server.vt == VT_BSTR ? server.bstrVal : NULL);
	replace_text(&self->bypass, bypass.vt == VT_BSTR ? bypass.bstrVal : NULL);
	if (self->session) {
		WINHTTP_PROXY_INFO info = {self->proxy_kind, self->proxy, self->bypass};
		if (!WinHttpSetOption(self->session, WINHTTP_OPTION_PROXY, &info, sizeof info))
			return refused(GetLastError());
	}
	return S_OK;
}

static HRESULT WINAPI request_SetCredentials(http *self, BSTR user, BSTR password, HTTPREQUEST_SETCREDENTIALS_FLAGS flags)
{
	if (self->state < STATE_OPEN)
		return refused(ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN);
	if (flags != HTTPREQUEST_SETCREDENTIALS_FOR_SERVER && flags != HTTPREQUEST_SETCREDENTIALS_FOR_PROXY)
		return E_INVALIDARG;
	return WinHttpSetCredentials(self->request, flags == HTTPREQUEST_SETCREDENTIALS_FOR_PROXY ? WINHTTP_AUTH_TARGET_PROXY : WINHTTP_AUTH_TARGET_SERVER,
		WINHTTP_AUTH_SCHEME_BASIC, user, password, NULL) ? S_OK : refused(GetLastError());
}

static void close_handles(http *self)
{
	if (self->request)
		WinHttpCloseHandle(self->request);
	if (self->connection)
		WinHttpCloseHandle(self->connection);
	self->request = self->connection = NULL;
	release_memory(self->answer);
	self->answer = NULL;
	self->answer_size = 0;
	self->state = STATE_NEW;
}

static HRESULT open_session(http *self)
{
	const WCHAR *proxy = self->proxy_kind == WINHTTP_ACCESS_TYPE_NAMED_PROXY ? self->proxy : NULL;
	if (self->session)
		return S_OK;
	self->session = WinHttpOpen(self->agent ? self->agent : L"Mozilla/4.0 (compatible; Win32; WinHttp.WinHttpRequest.5)", self->proxy_kind, proxy,
		proxy ? self->bypass : NULL, 0);
	return self->session ? S_OK : refused(GetLastError());
}

static BOOL truth(const VARIANT *value, BOOL otherwise)
{
	VARIANT turned;
	VariantInit(&turned);
	if (value->vt == VT_ERROR || value->vt == VT_EMPTY || FAILED(VariantChangeType(&turned, (VARIANT *)value, 0, VT_BOOL)))
		return otherwise;
	return turned.boolVal != VARIANT_FALSE;
}

static HRESULT WINAPI request_Open(http *self, BSTR method, BSTR url, VARIANT asynchronous)
{
	static const WCHAR *any[] = {L"*/*", NULL};
	URL_COMPONENTS parts = {.dwStructSize = sizeof parts, .dwSchemeLength = ~0U, .dwHostNameLength = ~0U, .dwUrlPathLength = ~0U, .dwExtraInfoLength = ~0U};
	WCHAR *host, *verb, *at;
	HRESULT status;
	if (!method || !url)
		return E_INVALIDARG;
	if (!WinHttpCrackUrl(url, 0, 0, &parts))
		return refused(GetLastError());
	/* A request that is still going on is given up. */
	exchange_end(self);
	close_handles(self);
	if (FAILED(status = open_session(self)))
		return status;
	if (!(host = allocate(((SIZE_T)parts.dwHostNameLength + 1) * sizeof(WCHAR))) || !(verb = copy_text(method))) {
		release_memory(host);
		return E_OUTOFMEMORY;
	}
	memcpy(host, parts.lpszHostName, parts.dwHostNameLength * sizeof(WCHAR));
	for (at = verb; *at; ++at)
		if (*at >= L'a' && *at <= L'z')
			*at -= 32;
	replace_text(&self->url, url);
	self->asynchronous = truth(&asynchronous, FALSE);
	self->aborted = FALSE;
	/* The path goes on into the query, which ends where a fragment starts. */
	at = copy_text(parts.dwUrlPathLength || parts.dwExtraInfoLength ? parts.lpszUrlPath : L"/");
	if (at && StrChrW(at, L'#'))
		*StrChrW(at, L'#') = 0;
	if (!at)
		status = E_OUTOFMEMORY;
	else if (!(self->connection = WinHttpConnect(self->session, host, parts.nPort, 0)) ||
		!(self->request = WinHttpOpenRequest(self->connection, verb, at, NULL, WINHTTP_NO_REFERER, any,
			(parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) | (self->options[WinHttpRequestOption_EscapePercentInURL] ? WINHTTP_FLAG_ESCAPE_PERCENT : 0) |
				(self->options[WinHttpRequestOption_UrlEscapeDisable] ? WINHTTP_FLAG_ESCAPE_DISABLE : 0) |
				(self->options[WinHttpRequestOption_UrlEscapeDisableQuery] ? WINHTTP_FLAG_ESCAPE_DISABLE_QUERY : 0))))
		status = refused(GetLastError());
	release_memory(at);
	release_memory(host);
	release_memory(verb);
	if (FAILED(status)) {
		close_handles(self);
		return status;
	}
	self->state = STATE_OPEN;
	return S_OK;
}

static HRESULT WINAPI request_SetRequestHeader(http *self, BSTR name, BSTR value)
{
	WCHAR *line;
	BOOL done;
	if (!name || !*name)
		return E_INVALIDARG;
	if (self->state < STATE_OPEN)
		return refused(ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN);
	if (self->state >= STATE_SENT)
		return refused(ERROR_WINHTTP_CANNOT_CALL_AFTER_SEND);
	if (!(line = allocate(((SIZE_T)lstrlenW(name) + (value ? lstrlenW(value) : 0) + 5) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	lstrcpyW(line, name);
	lstrcatW(line, L": ");
	if (value)
		lstrcatW(line, value);
	lstrcatW(line, L"\r\n");
	/* A header without a value is taken away. */
	done = WinHttpAddRequestHeaders(self->request, line, ~0U, value && *value ? WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE : WINHTTP_ADDREQ_FLAG_REPLACE);
	release_memory(line);
	return done || !value || !*value ? S_OK : refused(GetLastError());
}

/* ---- sending ---- */

static HRESULT read_stream(http *self, IUnknown *source)
{
	IStream *stream;
	HRESULT status = IUnknown_QueryInterface(source, &IID_IStream, (void **)&stream);
	DWORD room = 0;
	if (FAILED(status))
		return status;
	for (;;) {
		ULONG got = 0;
		if (self->body_size == room) {
			BYTE *const grown = allocate(room = room ? room * 2 : 65536);
			if (!grown) {
				status = E_OUTOFMEMORY;
				break;
			}
			if (self->body)
				memcpy(grown, self->body, self->body_size);
			release_memory(self->body);
			self->body = grown;
		}
		status = IStream_Read(stream, self->body + self->body_size, room - self->body_size, &got);
		if (FAILED(status) || !got)
			break;
		self->body_size += got;
	}
	IStream_Release(stream);
	return FAILED(status) ? status : S_OK;
}

static HRESULT keep_body(http *self, const VARIANT *body)
{
	const VARIANT *value = body->vt == (VT_BYREF | VT_VARIANT) ? body->pvarVal : body;
	release_memory(self->body);
	self->body = NULL;
	self->body_size = 0;
	if (value->vt == VT_EMPTY || value->vt == VT_ERROR || value->vt == VT_NULL)
		return S_OK;
	if (value->vt == VT_UNKNOWN || value->vt == VT_DISPATCH)
		return value->punkVal ? read_stream(self, value->punkVal) : S_OK;
	if ((value->vt & ~VT_BYREF) == (VT_ARRAY | VT_UI1)) {
		SAFEARRAY *const bytes = value->vt & VT_BYREF ? *value->pparray : value->parray;
		LONG low = 0, high = -1;
		void *data;
		HRESULT status = SafeArrayGetLBound(bytes, 1, &low);
		if (SUCCEEDED(status))
			status = SafeArrayGetUBound(bytes, 1, &high);
		if (FAILED(status) || high < low || FAILED(status = SafeArrayAccessData(bytes, &data)))
			return status;
		self->body_size = (DWORD)(high - low + 1);
		if ((self->body = allocate(self->body_size)))
			memcpy(self->body, data, self->body_size);
		else
			status = E_OUTOFMEMORY;
		SafeArrayUnaccessData(bytes);
		return status;
	} else {
		VARIANT text;
		HRESULT status;
		int length;
		VariantInit(&text);
		if (FAILED(status = VariantChangeType(&text, (VARIANT *)value, 0, VT_BSTR)))
			return status;
		length = (int)SysStringLen(text.bstrVal);
		self->body_size = length ? (DWORD)WideCharToMultiByte(CP_UTF8, 0, text.bstrVal, length, NULL, 0, NULL, NULL) : 0;
		if (self->body_size && !(self->body = allocate(self->body_size)))
			status = E_OUTOFMEMORY;
		else if (self->body_size)
			WideCharToMultiByte(CP_UTF8, 0, text.bstrVal, length, (char *)self->body, (int)self->body_size, NULL, NULL);
		VariantClear(&text);
		return status;
	}
}

static HRESULT WINAPI request_Send(http *self, VARIANT body)
{
	HRESULT status;
	if (self->state < STATE_OPEN)
		return refused(ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN);
	if (self->state >= STATE_SENT)
		return refused(ERROR_WINHTTP_CANNOT_CALL_AFTER_SEND);
	if (FAILED(status = keep_body(self, &body)))
		return status;
	return exchange_start(self);
}

static HRESULT WINAPI request_WaitForResponse(http *self, VARIANT timeout, VARIANT_BOOL *succeeded)
{
	VARIANT seconds;
	DWORD wait = INFINITE;
	BOOL come;
	if (self->state < STATE_SENT)
		return refused(ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND);
	VariantInit(&seconds);
	if (timeout.vt != VT_ERROR && timeout.vt != VT_EMPTY && SUCCEEDED(VariantChangeType(&seconds, &timeout, 0, VT_I4)) && seconds.lVal >= 0)
		wait = (DWORD)seconds.lVal > 4000000 ? INFINITE : (DWORD)seconds.lVal * 1000;
	come = exchange_wait(self, wait);
	if (succeeded)
		*succeeded = come ? VARIANT_TRUE : VARIANT_FALSE;
	return come && self->failure ? refused(self->failure) : S_OK;
}

static HRESULT WINAPI request_Abort(http *self)
{
	self->aborted = TRUE;
	exchange_end(self);
	close_handles(self);
	return S_OK;
}

/* ---- the answer ---- */

static HRESULT answered(http *self)
{
	if (self->state < STATE_SENT)
		return refused(ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND);
	if (self->state == STATE_SENT)
		return E_PENDING;
	return self->failure ? refused(self->failure) : S_OK;
}

WCHAR *answer_header(const http *self, DWORD which, const WCHAR *name)
{
	DWORD size = 0;
	WCHAR *text;
	WinHttpQueryHeaders(self->request, which, name, NULL, &size, NULL);
	if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !(text = allocate(size + sizeof(WCHAR))))
		return NULL;
	if (WinHttpQueryHeaders(self->request, which, name, text, &size, NULL))
		return text;
	release_memory(text);
	return NULL;
}

static HRESULT give_header(http *self, DWORD which, const WCHAR *name, BSTR *out)
{
	HRESULT status = out ? answered(self) : E_INVALIDARG;
	WCHAR *text;
	if (out)
		*out = NULL;
	if (FAILED(status))
		return status;
	SetLastError(0);
	if (!(text = answer_header(self, which, name)))
		return refused(GetLastError() ? GetLastError() : ERROR_WINHTTP_HEADER_NOT_FOUND);
	status = give_text(out, text);
	release_memory(text);
	return status;
}

static HRESULT WINAPI request_GetResponseHeader(http *self, BSTR name, BSTR *out)
{
	return name ? give_header(self, WINHTTP_QUERY_CUSTOM, name, out) : E_INVALIDARG;
}

static HRESULT WINAPI request_GetAllResponseHeaders(http *self, BSTR *out) { return give_header(self, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, out); }
static HRESULT WINAPI request_StatusText(http *self, BSTR *out) { return give_header(self, WINHTTP_QUERY_STATUS_TEXT, NULL, out); }

static HRESULT WINAPI request_Status(http *self, LONG *out)
{
	const HRESULT status = out ? answered(self) : E_INVALIDARG;
	DWORD size = sizeof *out;
	if (FAILED(status))
		return status;
	return WinHttpQueryHeaders(self->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, out, &size, NULL) ? S_OK : refused(GetLastError());
}

/* The code page of the text by the charset the answer names, by the mark it starts with, or UTF-8. */
static UINT page_of(const http *self, DWORD *skip)
{
	static const struct {
		const WCHAR *name;
		UINT page;
	} names[] = {{L"utf-8", CP_UTF8}, {L"iso-8859-1", 1252}, {L"us-ascii", 1252}, {L"iso-8859-15", 28605}, {L"utf-16", 1200}, {L"shift_jis", 932},
		{L"gb2312", 936}, {L"gbk", 936}, {L"big5", 950}, {L"euc-kr", 949}, {L"koi8-r", 20866}, {L"iso-8859-2", 28592}, {L"iso-8859-5", 28595}, {L"iso-8859-9", 1254}};
	WCHAR *const kind = answer_header(self, WINHTTP_QUERY_CONTENT_TYPE, NULL), *named = kind ? StrStrIW(kind, L"charset=") : NULL, *end;
	const BYTE *const bytes = self->answer;
	UINT page = CP_UTF8, at;
	*skip = 0;
	if (named) {
		named += 8;
		if (*named == L'"')
			++named;
		for (end = named; *end && *end != L';' && *end != L'"' && *end != L' '; ++end)
			;
		*end = 0;
		if (!StrCmpNIW(named, L"windows-", 8))
			page = (UINT)StrToIntW(named + 8);
		for (at = 0; at < ARRAYSIZE(names); ++at)
			if (!lstrcmpiW(named, names[at].name))
				page = names[at].page;
	}
	release_memory(kind);
	if (self->answer_size >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) {
		*skip = 3;
		return CP_UTF8;
	}
	if (self->answer_size >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe) {
		*skip = 2;
		return 1200;
	}
	return page;
}

static HRESULT WINAPI request_ResponseText(http *self, BSTR *out)
{
	const HRESULT status = out ? answered(self) : E_INVALIDARG;
	DWORD skip;
	const char *text;
	int size, length;
	UINT page;
	if (out)
		*out = NULL;
	if (FAILED(status))
		return status;
	page = page_of(self, &skip);
	text = (const char *)self->answer + skip;
	size = (int)(self->answer_size - skip);
	if (page == 1200)
		return (*out = SysAllocStringLen((const WCHAR *)text, (UINT)size / sizeof(WCHAR))) ? S_OK : E_OUTOFMEMORY;
	length = size > 0 ? MultiByteToWideChar(page, 0, text, size, NULL, 0) : 0;
	if (size > 0 && !length) {
		page = CP_UTF8;
		length = MultiByteToWideChar(page, 0, text, size, NULL, 0);
	}
	if (!(*out = SysAllocStringLen(NULL, (UINT)length)))
		return E_OUTOFMEMORY;
	if (length)
		MultiByteToWideChar(page, 0, text, size, *out, length);
	return S_OK;
}

static HRESULT WINAPI request_ResponseBody(http *self, VARIANT *out)
{
	const HRESULT status = out ? answered(self) : E_INVALIDARG;
	SAFEARRAY *bytes;
	void *data;
	if (FAILED(status))
		return status;
	out->vt = VT_EMPTY;
	if (!(bytes = SafeArrayCreateVector(VT_UI1, 0, self->answer_size)))
		return E_OUTOFMEMORY;
	if (self->answer_size && SUCCEEDED(SafeArrayAccessData(bytes, &data))) {
		memcpy(data, self->answer, self->answer_size);
		SafeArrayUnaccessData(bytes);
	}
	out->vt = VT_ARRAY | VT_UI1;
	out->parray = bytes;
	return S_OK;
}

static HRESULT WINAPI request_ResponseStream(http *self, VARIANT *out)
{
	const HRESULT status = out ? answered(self) : E_INVALIDARG;
	IStream *stream;
	if (FAILED(status))
		return status;
	out->vt = VT_EMPTY;
	if (!(stream = SHCreateMemStream(self->answer, self->answer_size)))
		return E_OUTOFMEMORY;
	out->vt = VT_UNKNOWN;
	out->punkVal = (IUnknown *)stream;
	return S_OK;
}

/* ---- options ---- */

static HRESULT WINAPI request_get_Option(http *self, WinHttpRequestOption which, VARIANT *out)
{
	if (!out || (UINT)which >= OPTIONS)
		return E_INVALIDARG;
	switch (which) {
	case WinHttpRequestOption_UserAgentString:
		out->vt = VT_BSTR;
		return give_text(&out->bstrVal, self->agent ? self->agent : L"Mozilla/4.0 (compatible; Win32; WinHttp.WinHttpRequest.5)");
	case WinHttpRequestOption_URL:
		if (self->state < STATE_OPEN)
			return refused(ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN);
		out->vt = VT_BSTR;
		/* After redirects, where the answer came from. */
		if (self->state == STATE_ANSWERED) {
			DWORD size = 0;
			WCHAR *place;
			WinHttpQueryOption(self->request, WINHTTP_OPTION_URL, NULL, &size);
			if (size && (place = allocate(size + sizeof(WCHAR)))) {
				const BOOL told = WinHttpQueryOption(self->request, WINHTTP_OPTION_URL, place, &size);
				const HRESULT status = told ? give_text(&out->bstrVal, place) : S_FALSE;
				release_memory(place);
				if (told)
					return status;
			}
		}
		return give_text(&out->bstrVal, self->url);
	case WinHttpRequestOption_URLCodePage:
	case WinHttpRequestOption_SslErrorIgnoreFlags:
	case WinHttpRequestOption_SecureProtocols:
	case WinHttpRequestOption_MaxAutomaticRedirects:
	case WinHttpRequestOption_MaxResponseHeaderSize:
	case WinHttpRequestOption_MaxResponseDrainSize:
		out->vt = VT_I4;
		out->lVal = (LONG)self->options[which];
		return S_OK;
	case WinHttpRequestOption_SelectCertificate:
		return E_INVALIDARG;
	default:
		out->vt = VT_BOOL;
		out->boolVal = self->options[which] ? VARIANT_TRUE : VARIANT_FALSE;
		return S_OK;
	}
}

static HRESULT WINAPI request_put_Option(http *self, WinHttpRequestOption which, VARIANT value)
{
	VARIANT turned;
	HRESULT status;
	VariantInit(&turned);
	if ((UINT)which >= OPTIONS || which == WinHttpRequestOption_URL)
		return E_INVALIDARG;
	if (which == WinHttpRequestOption_UserAgentString) {
		if (FAILED(status = VariantChangeType(&turned, &value, 0, VT_BSTR)))
			return status;
		replace_text(&self->agent, turned.bstrVal ? turned.bstrVal : L"");
		VariantClear(&turned);
		if (self->session)
			WinHttpSetOption(self->session, WINHTTP_OPTION_USER_AGENT, self->agent, (DWORD)lstrlenW(self->agent) + 1);
		if (self->request)
			WinHttpSetOption(self->request, WINHTTP_OPTION_USER_AGENT, self->agent, (DWORD)lstrlenW(self->agent) + 1);
		return S_OK;
	}
	if (which == WinHttpRequestOption_SelectCertificate)
		return S_OK;
	if (FAILED(status = VariantChangeType(&turned, &value, 0, VT_I4)))
		return status;
	if (which == WinHttpRequestOption_SslErrorIgnoreFlags && turned.lVal & ~(SslErrorFlag_Ignore_All))
		return E_INVALIDARG;
	self->options[which] = (DWORD)turned.lVal;
	return S_OK;
}

static HRESULT WINAPI request_SetTimeouts(http *self, LONG resolve, LONG connect, LONG send, LONG receive)
{
	const LONG given[4] = {resolve, connect, send, receive};
	int index;
	for (index = 0; index < 4; ++index)
		if (given[index] < -1)
			return E_INVALIDARG;
	memcpy(self->timeouts, given, sizeof given);
	return S_OK;
}

/* A certificate of the user's own store: servers here are met without one. */
static HRESULT WINAPI request_SetClientCertificate(http *self, BSTR name) { return name ? S_OK : E_INVALIDARG; }

static HRESULT WINAPI request_SetAutoLogonPolicy(http *self, WinHttpRequestAutoLogonPolicy policy)
{
	if (policy < AutoLogonPolicy_Always || policy > AutoLogonPolicy_Never)
		return E_INVALIDARG;
	self->autologon = policy;
	return S_OK;
}

/* ---- the object ---- */

static const IWinHttpRequestVtbl methods = {BASE, (void *)request_SetProxy, (void *)request_SetCredentials, (void *)request_Open, (void *)request_SetRequestHeader,
	(void *)request_GetResponseHeader, (void *)request_GetAllResponseHeaders, (void *)request_Send, (void *)request_Status, (void *)request_StatusText,
	(void *)request_ResponseText, (void *)request_ResponseBody, (void *)request_ResponseStream, (void *)request_get_Option, (void *)request_put_Option,
	(void *)request_WaitForResponse, (void *)request_Abort, (void *)request_SetTimeouts, (void *)request_SetClientCertificate, (void *)request_SetAutoLogonPolicy};

static const member members[] = {{L"SetProxy", 7, DISPATCH_METHOD, "lvv", 0, 2, 13}, {L"SetCredentials", 8, DISPATCH_METHOD, "ssl", 0, 0, 14},
	{L"Open", 9, DISPATCH_METHOD, "ssv", 0, 1, 1}, {L"SetRequestHeader", 10, DISPATCH_METHOD, "ss", 0, 0, 2}, {L"GetResponseHeader", 11, DISPATCH_METHOD, "s", 's', 0, 3},
	{L"GetAllResponseHeaders", 12, DISPATCH_METHOD, "", 's', 0, 4}, {L"Send", 13, DISPATCH_METHOD, "v", 0, 1, 5}, {L"Status", 14, DISPATCH_PROPERTYGET, "", 'l', 0, 7},
	{L"StatusText", 15, DISPATCH_PROPERTYGET, "", 's', 0, 8}, {L"ResponseText", 16, DISPATCH_PROPERTYGET, "", 's', 0, 9},
	{L"ResponseBody", 17, DISPATCH_PROPERTYGET, "", 'v', 0, 10}, {L"ResponseStream", 18, DISPATCH_PROPERTYGET, "", 'v', 0, 11},
	{L"Option", 19, DISPATCH_PROPERTYGET, "l", 'v', 0, 6}, {L"Option", 20, DISPATCH_PROPERTYPUT, "lv", 0, 0, 6}, {L"WaitForResponse", 21, DISPATCH_METHOD, "v", 'b', 1, 15},
	{L"Abort", 22, DISPATCH_METHOD, "", 0, 0, 12}, {L"SetTimeouts", 23, DISPATCH_METHOD, "llll", 0, 0, 16}, {L"SetClientCertificate", 24, DISPATCH_METHOD, "s", 0, 0, 17},
	{L"SetAutoLogonPolicy", 25, DISPATCH_METHOD, "l", 0, 0, 18}};

static void http_end(thing *base)
{
	http *const self = (http *)base;
	self->aborted = TRUE;
	exchange_end(self);
	close_handles(self);
	if (self->session)
		WinHttpCloseHandle(self->session);
	events_end(self);
	release_memory(self->agent);
	release_memory(self->url);
	release_memory(self->proxy);
	release_memory(self->bypass);
	release_memory(self->body);
}

static const thing_kind kind = {{&IID_IWinHttpRequest}, members, ARRAYSIZE(members), http_end, events_face, .type = L"IWinHttpRequest"};

HRESULT http_create(IDispatch **out)
{
	http *const self = thing_new(sizeof *self, &methods, &kind);
	*out = (IDispatch *)self;
	if (!self)
		return E_OUTOFMEMORY;
	self->proxy_kind = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
	self->options[WinHttpRequestOption_URLCodePage] = CP_UTF8;
	self->options[WinHttpRequestOption_EnableRedirects] = TRUE;
	self->options[WinHttpRequestOption_SecureProtocols] = 0xa80;
	self->options[WinHttpRequestOption_RevertImpersonationOverSsl] = TRUE;
	self->options[WinHttpRequestOption_EnableHttp1_1] = TRUE;
	self->options[WinHttpRequestOption_MaxAutomaticRedirects] = 10;
	self->options[WinHttpRequestOption_MaxResponseHeaderSize] = 64 * 1024;
	self->options[WinHttpRequestOption_MaxResponseDrainSize] = 1024 * 1024;
	self->timeouts[0] = 0;
	self->timeouts[1] = 60000;
	self->timeouts[2] = self->timeouts[3] = 30000;
	self->autologon = AutoLogonPolicy_OnlyIfBypassProxy;
	events_start(self);
	return S_OK;
}
