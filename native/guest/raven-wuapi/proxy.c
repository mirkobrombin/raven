/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: the way to the servers that a program sets for its session. */
#include "wuapi.h"

typedef struct {
	thing base;
	BSTR address, user, password;
	IDispatch *bypass;
	VARIANT_BOOL local, detect;
} proxy;

static void proxy_end(thing *base)
{
	proxy *const self = (proxy *)base;
	SysFreeString(self->address);
	SysFreeString(self->user);
	SysFreeString(self->password);
	set_object(&self->bypass, NULL);
}

KEEPS_TEXT(proxy, Address, address)
KEEPS_TEXT(proxy, UserName, user)
KEEPS_FLAG(proxy, BypassProxyOnLocal, local)
KEEPS_FLAG(proxy, AutoDetect, detect)

static HRESULT WINAPI proxy_get_BypassList(proxy *self, IDispatch **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->bypass) {
		const HRESULT status = strings_create(&self->bypass);
		if (FAILED(status))
			return status;
	}
	return copy_object(out, self->bypass);
}

static HRESULT WINAPI proxy_put_BypassList(proxy *self, IDispatch *value) { return set_object(&self->bypass, value); }
static HRESULT WINAPI proxy_get_ReadOnly(proxy *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_FALSE, S_OK) : E_POINTER; }
static HRESULT WINAPI proxy_SetPassword(proxy *self, BSTR value) { return set_text(&self->password, value); }
/* Nothing is ever fetched, so there is nothing to ask a password for. */
static HRESULT WINAPI proxy_PromptForCredentials(proxy *self, IUnknown *parent, BSTR title) { return S_OK; }
static HRESULT WINAPI proxy_PromptForCredentialsFromHwnd(proxy *self, HWND parent, BSTR title) { return S_OK; }

static const void *const proxy_methods[] = {BASE, (void *)proxy_get_Address, (void *)proxy_put_Address, (void *)proxy_get_BypassList, (void *)proxy_put_BypassList,
	(void *)proxy_get_BypassProxyOnLocal, (void *)proxy_put_BypassProxyOnLocal, (void *)proxy_get_ReadOnly, (void *)proxy_get_UserName, (void *)proxy_put_UserName,
	(void *)proxy_SetPassword, (void *)proxy_PromptForCredentials, (void *)proxy_PromptForCredentialsFromHwnd, (void *)proxy_get_AutoDetect,
	(void *)proxy_put_AutoDetect};
static const thing_kind proxy_kind = {{&IID_IWebProxy}, proxy_members, ARRAYSIZE(proxy_members), proxy_end, .type = L"IWebProxy"};

HRESULT proxy_create(IDispatch **out)
{
	proxy *const made = thing_new(sizeof *made, proxy_methods, &proxy_kind);
	if (made)
		made->detect = VARIANT_TRUE;
	return give_new(made, out);
}
