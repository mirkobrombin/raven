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

/* A new path of the same place with another object. */
static HRESULT WINAPI path_put_RelPath(object_path *self, BSTR text)
{
	BSTR server = NULL, space = NULL;
	HRESULT status;
	path_get_Server(self, &server);
	path_get_Namespace(self, &space);
	if (SUCCEEDED(status = set_text(self, text))) {
		if (server && *server)
			IWbemPath_SetServer(self->real, server);
		if (space && *space)
			status = path_put_Namespace(self, space);
	}
	SysFreeString(server);
	SysFreeString(space);
	return status;
}

static HRESULT WINAPI path_get_DisplayName(object_path *self, BSTR *out)
{
	BSTR path;
	WCHAR *text;
	int prefix;
	HRESULT status = path_get_Path(self, &path);
	if (FAILED(status))
		return status;
	if (!(text = allocate((lstrlenW(path) + lstrlenW(self->locale) + lstrlenW(self->authority) + 80) * sizeof *text))) {
		SysFreeString(path);
		return E_OUTOFMEMORY;
	}
	lstrcpyW(text, L"WINMGMTS:{");
	if (self->authority[0]) {
		lstrcatW(text, L"authority=");
		lstrcatW(text, self->authority);
		lstrcatW(text, L",");
	}
	lstrcatW(text, L"authenticationLevel=pktPrivacy,impersonationLevel=impersonate}");
	prefix = lstrlenW(text);
	if (self->locale[0]) {
		lstrcpyW(text + prefix, L"[locale=");
		lstrcatW(text, self->locale);
		lstrcatW(text, L"]");
	}
	if (path[0]) {
		lstrcatW(text, L"!");
		lstrcatW(text, path);
	}
	SysFreeString(path);
	status = give_text(out, text);
	release_memory(text);
	return status;
}

static HRESULT WINAPI path_put_DisplayName(object_path *self, BSTR text)
{
	const WCHAR *at = text ? text : L"";
	if (StrCmpNIW(at, L"winmgmts:", 9))
		return tell(WBEM_E_INVALID_PARAMETER);
	at += 9;
	if (*at == '{' && (at = StrChrW(at, '}')))
		++at;
	if (at && *at == '[' && (at = StrChrW(at, ']')))
		++at;
	if (!at)
		return tell(WBEM_E_INVALID_PARAMETER);
	return set_text(self, *at == '!' ? at + 1 : at);
}

static HRESULT WINAPI path_get_Class(object_path *self, BSTR *out)
{
	WCHAR name[300];
	ULONG length = ARRAYSIZE(name);
	return give_text(out, SUCCEEDED(IWbemPath_GetClassName(self->real, &length, name)) ? name : L"");
}

static HRESULT WINAPI path_put_Class(object_path *self, BSTR name) { return tell(IWbemPath_SetClassName(self->real, name)); }

static HRESULT kind_of(object_path *self, ULONGLONG wanted, VARIANT_BOOL *out)
{
	ULONGLONG kind = 0;
	IWbemPath_GetInfo(self->real, 0, &kind);
	*out = kind & wanted ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT set_keys(object_path *self, BOOL single)
{
	IWbemPathKeyList *keys;
	HRESULT status = IWbemPath_GetKeyList(self->real, &keys);
	if (FAILED(status))
		return tell(status);
	status = IWbemPathKeyList_RemoveAllKeys(keys, 0);
	if (SUCCEEDED(status) && single)
		status = IWbemPathKeyList_MakeSingleton(keys, TRUE);
	IWbemPathKeyList_Release(keys);
	return tell(status);
}

static HRESULT WINAPI path_get_IsClass(object_path *self, VARIANT_BOOL *out) { return kind_of(self, WBEMPATH_INFO_IS_CLASS_REF, out); }
static HRESULT WINAPI path_SetAsClass(object_path *self) { return set_keys(self, FALSE); }
static HRESULT WINAPI path_get_IsSingleton(object_path *self, VARIANT_BOOL *out) { return kind_of(self, WBEMPATH_INFO_CONTAINS_SINGLETON, out); }
static HRESULT WINAPI path_SetAsSingleton(object_path *self) { return set_keys(self, TRUE); }

/* The keys as they are at this moment. */
static HRESULT WINAPI path_get_Keys(object_path *self, IDispatch **out)
{
	IWbemPathKeyList *keys = NULL;
	ULONG count = 0, index;
	HRESULT status = value_set_create(out);
	if (FAILED(status) || FAILED(IWbemPath_GetKeyList(self->real, &keys)))
		return status;
	IWbemPathKeyList_GetCount(keys, &count);
	for (index = 0; index < count; ++index) {
		WCHAR name[300];
		ULONG length = ARRAYSIZE(name), type = 0;
		VARIANT value;
		VariantInit(&value);
		name[0] = 0;
		if (FAILED(IWbemPathKeyList_GetKey2(keys, index, 0, &length, name, &value, &type)))
			continue;
		value_set_add(*out, name, &value);
		VariantClear(&value);
	}
	IWbemPathKeyList_Release(keys);
	return S_OK;
}

static HRESULT WINAPI path_get_Security(object_path *self, void *out) { return security_of(&self->security, out); }

static HRESULT keep_text(WCHAR **place, const WCHAR *text)
{
	WCHAR *const made = copy_text(text);
	if (!made)
		return E_OUTOFMEMORY;
	release_memory(*place);
	*place = made;
	return S_OK;
}

static HRESULT WINAPI path_get_Locale(object_path *self, BSTR *out) { return give_text(out, self->locale); }
static HRESULT WINAPI path_put_Locale(object_path *self, BSTR text) { return keep_text(&self->locale, text); }
static HRESULT WINAPI path_get_Authority(object_path *self, BSTR *out) { return give_text(out, self->authority); }
static HRESULT WINAPI path_put_Authority(object_path *self, BSTR text) { return keep_text(&self->authority, text); }

static const void *const path_methods[] = {BASE, path_get_Path, path_put_Path, path_get_RelPath, path_put_RelPath, path_get_Server, path_put_Server, path_get_Namespace,
	path_put_Namespace, path_get_ParentNamespace, path_get_DisplayName, path_put_DisplayName, path_get_Class, path_put_Class, path_get_IsClass, path_SetAsClass,
	path_get_IsSingleton, path_SetAsSingleton, path_get_Keys, path_get_Security, path_get_Locale, path_put_Locale, path_get_Authority, path_put_Authority};
static const member path_members[] = {{L"Path", 7, GET, "", 's'}, {L"Path", 8, PUT, "s"}, {L"RelPath", 9, GET, "", 's', 0, 1}, {L"RelPath", 10, PUT, "s", 0, 0, 1},
	{L"Server", 11, GET, "", 's', 0, 2}, {L"Server", 12, PUT, "s", 0, 0, 2}, {L"Namespace", 13, GET, "", 's', 0, 3}, {L"Namespace", 14, PUT, "s", 0, 0, 3},
	{L"ParentNamespace", 15, GET, "", 's', 0, 4}, {L"DisplayName", 16, GET, "", 's', 0, 5}, {L"DisplayName", 17, PUT, "s", 0, 0, 5}, {L"Class", 18, GET, "", 's', 0, 6},
	{L"Class", 19, PUT, "s", 0, 0, 6}, {L"IsClass", 20, GET, "", 'b', 0, 7}, {L"SetAsClass", 21, METHOD, "", 0, 0, 8}, {L"IsSingleton", 22, GET, "", 'b', 0, 9},
	{L"SetAsSingleton", 23, METHOD, "", 0, 0, 10}, {L"Keys", 24, GET, "", 'u', 0, 11}, {L"Security_", 25, GET, "", 'u', 0, 12}, {L"Locale", 26, GET, "", 's', 0, 13},
	{L"Locale", 27, PUT, "s", 0, 0, 13}, {L"Authority", 28, GET, "", 's', 0, 14}, {L"Authority", 29, PUT, "s", 0, 0, 14}};

static void path_end(thing *face)
{
	object_path *const self = (object_path *)face;
	if (self->real)
		IWbemPath_Release(self->real);
	if (self->security)
		IDispatch_Release(self->security);
	release_memory(self->locale);
	release_memory(self->authority);
}

static const thing_kind path_kind = KIND(SWbemObjectPath, path_members, path_end, NULL, L"Path");

HRESULT path_create(IDispatch **out)
{
	object_path *const made = thing_new(sizeof *made, path_methods, &path_kind);
	HRESULT status;
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	made->locale = copy_text(NULL);
	made->authority = copy_text(NULL);
	status = CoCreateInstance(&path_class, NULL, CLSCTX_INPROC_SERVER, &path_iid, (void **)&made->real);
	if (FAILED(status))
		return thing_Release(made), status;
	*out = (IDispatch *)made;
	return S_OK;
}

HRESULT path_new(const WCHAR *text, void *out)
{
	HRESULT status = path_create(out);
	if (SUCCEEDED(status) && text && *text)
		set_text(*(object_path **)out, text);
	return status;
}
