/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the path of an object, in parts scripts read and change. */
#include "wbemdisp.h"

static const CLSID path_class = {0xcf4cc405, 0xe2c5, 0x4ddd, {0xb3, 0xce, 0x5e, 0x75, 0x82, 0xd8, 0xc9, 0xfa}};

static const IID path_iid = {0x3bc15af2, 0x736c, 0x477e, {0x9e, 0x51, 0x23, 0x8a, 0xf8, 0x66, 0x7d, 0xcc}};

typedef struct {
	thing base;
	IWbemPath *real;
	IDispatch *security;
	WCHAR *locale, *authority;
} object_path;

static HRESULT text_of(object_path *self, LONG flags, BSTR *out)
{
	ULONG length = 0;
	HRESULT status = IWbemPath_GetText(self->real, flags, &length, NULL);
	*out = NULL;
	if (FAILED(status) || !length)
		return give_text(out, L"");
	if (!(*out = SysAllocStringLen(NULL, length)))
		return E_OUTOFMEMORY;
	if (FAILED(status = IWbemPath_GetText(self->real, flags, &length, *out))) {
		SysFreeString(*out);
		return give_text(out, L"");
	}
	/* The length counts the end of the text. */
	SysReAllocStringLen(out, *out, (UINT)lstrlenW(*out));
	return S_OK;
}

static HRESULT set_text(object_path *self, const WCHAR *text)
{
	return tell(text && *text ? IWbemPath_SetText(self->real, WBEMPATH_CREATE_ACCEPT_ALL, text) : IWbemPath_SetText(self->real, WBEMPATH_CREATE_ACCEPT_ALL, L""));
}

static HRESULT WINAPI path_get_Path(object_path *self, BSTR *out) { return text_of(self, WBEMPATH_GET_SERVER_TOO, out); }
static HRESULT WINAPI path_put_Path(object_path *self, BSTR text) { return set_text(self, text); }
static HRESULT WINAPI path_get_RelPath(object_path *self, BSTR *out) { return text_of(self, WBEMPATH_GET_RELATIVE_ONLY, out); }

static HRESULT WINAPI path_get_Server(object_path *self, BSTR *out)
{
	WCHAR name[300];
	ULONG length = ARRAYSIZE(name);
	return give_text(out, SUCCEEDED(IWbemPath_GetServer(self->real, &length, name)) ? name : L"");
}

static HRESULT WINAPI path_put_Server(object_path *self, BSTR name) { return tell(IWbemPath_SetServer(self->real, name)); }

/* The namespaces but for so many at the end. */
static HRESULT namespace_of(object_path *self, ULONG without, BSTR *out)
{
	WCHAR text[1024];
	ULONG count = 0, index, used = 0;
	IWbemPath_GetNamespaceCount(self->real, &count);
	text[0] = 0;
	for (index = 0; index + without < count; ++index) {
		ULONG length = ARRAYSIZE(text) - used - 1;
		if (index)
			text[used++] = '\\';
		if (FAILED(IWbemPath_GetNamespaceAt(self->real, index, &length, text + used)))
			break;
		used += (ULONG)lstrlenW(text + used);
	}
	text[used] = 0;
	return give_text(out, text);
}

static HRESULT WINAPI path_get_Namespace(object_path *self, BSTR *out) { return namespace_of(self, 0, out); }
static HRESULT WINAPI path_get_ParentNamespace(object_path *self, BSTR *out) { return namespace_of(self, 1, out); }

static HRESULT WINAPI path_put_Namespace(object_path *self, BSTR text)
{
	WCHAR *const kept = copy_text(text), *at = kept;
	ULONG index = 0;
	HRESULT status = IWbemPath_RemoveAllNamespaces(self->real);
	while (SUCCEEDED(status) && at && *at) {
		WCHAR *end = at;
		while (*end && *end != '\\' && *end != '/')
			++end;
		const BOOL more = *end != 0;
		*end = 0;
		if (*at)
			status = IWbemPath_SetNamespaceAt(self->real, index++, at);
		at = more ? end + 1 : end;
	}
	release_memory(kept);
	return tell(status);
}
