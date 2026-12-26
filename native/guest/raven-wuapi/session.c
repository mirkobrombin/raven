/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: the session a program begins with, which makes the other objects under the program's name. */
#include "wuapi.h"

typedef struct {
	thing base;
	BSTR client;
	IDispatch *proxy;
	LCID locale;
} session;

static void session_end(thing *base)
{
	session *const self = (session *)base;
	SysFreeString(self->client);
	set_object(&self->proxy, NULL);
}

KEEPS_TEXT(session, ClientApplicationID, client)

static HRESULT WINAPI session_get_ReadOnly(session *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_FALSE, S_OK) : E_POINTER; }

static HRESULT WINAPI session_get_WebProxy(session *self, IDispatch **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->proxy) {
		const HRESULT status = proxy_create(&self->proxy);
		if (FAILED(status))
			return status;
	}
	return copy_object(out, self->proxy);
}

static HRESULT WINAPI session_put_WebProxy(session *self, IDispatch *value) { return set_object(&self->proxy, value); }
static HRESULT WINAPI session_CreateUpdateSearcher(session *self, IDispatch **out) { return out ? searcher_new(self->client, out) : E_POINTER; }
static HRESULT WINAPI session_CreateUpdateDownloader(session *self, IDispatch **out) { return out ? downloader_new(self->client, out) : E_POINTER; }
static HRESULT WINAPI session_CreateUpdateInstaller(session *self, IDispatch **out) { return out ? installer_new(self->client, out) : E_POINTER; }
static HRESULT WINAPI session_get_UserLocale(session *self, LCID *out) { return out ? (*out = self->locale, S_OK) : E_POINTER; }
static HRESULT WINAPI session_put_UserLocale(session *self, LCID value) { return IsValidLocale(value, LCID_SUPPORTED) ? (self->locale = value, S_OK) : E_INVALIDARG; }
static HRESULT WINAPI session_CreateUpdateServiceManager(session *self, IDispatch **out) { return out ? manager_new(self->client, out) : E_POINTER; }

static HRESULT WINAPI session_QueryHistory(session *self, BSTR criteria, LONG start, LONG count, IDispatch **out)
{
	return criteria_read(criteria ? criteria : L"") ? history_query(start, count, out) : WU_E_INVALID_CRITERIA;
}

static const void *const session_methods[] = {BASE, (void *)session_get_ClientApplicationID, (void *)session_put_ClientApplicationID, (void *)session_get_ReadOnly,
	(void *)session_get_WebProxy, (void *)session_put_WebProxy, (void *)session_CreateUpdateSearcher, (void *)session_CreateUpdateDownloader,
	(void *)session_CreateUpdateInstaller, (void *)session_get_UserLocale, (void *)session_put_UserLocale, (void *)session_CreateUpdateServiceManager,
	(void *)session_QueryHistory};
static const thing_kind session_kind = {{&IID_IUpdateSession, &IID_IUpdateSession2, &IID_IUpdateSession3}, session_members, ARRAYSIZE(session_members), session_end,
	.type = L"IUpdateSession3"};

HRESULT session_create(IDispatch **out)
{
	session *const made = thing_new(sizeof *made, session_methods, &session_kind);
	if (made)
		made->locale = GetUserDefaultLCID();
	return give_new(made, out);
}
