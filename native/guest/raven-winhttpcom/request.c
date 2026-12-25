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
