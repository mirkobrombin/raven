/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: names such as winmgmts:{impersonationLevel=impersonate,(Debug)}!\\.\root\cimv2:Win32_Process, which stand for a
 * connection or an object. */
#include "wbemdisp.h"

static BOOL same(const WCHAR *text, int length, const WCHAR *word) { return lstrlenW(word) == length && !StrCmpNIW(text, word, length); }

static const WCHAR *const impersonations[] = {NULL, L"anonymous", L"identify", L"impersonate", L"delegate"};
static const WCHAR *const authentications[] = {L"default", L"none", L"connect", L"call", L"pkt", L"pktIntegrity", L"pktPrivacy"};

static int find_word(const WCHAR *const *words, int count, const WCHAR *text, int length)
{
	int index;
	for (index = 0; index < count; ++index)
		if (words[index] && same(text, length, words[index]))
			return index;
	return -1;
}

static const WCHAR *skip_spaces(const WCHAR *at)
{
	while (*at == ' ')
		++at;
	return at;
}

/* A list of privileges such as (Debug, !Shutdown). */
static const WCHAR *read_privileges(const WCHAR *at, ISWbemSecurity *security)
{
	ISWbemPrivilegeSet *set = NULL;
	ISWbemSecurity_get_Privileges(security, &set);
	while (at && *at && *at != ')') {
		const WCHAR *word = at = skip_spaces(at + 1);
		VARIANT_BOOL on = VARIANT_TRUE;
		WCHAR name[80];
		int length;
		ISWbemPrivilege *one = NULL;
		BSTR text;
		if (*word == '!') {
			on = VARIANT_FALSE;
			word = skip_spaces(word + 1);
		}
		for (at = word; *at && *at != ',' && *at != ')' && *at != ' '; ++at)
			;
		length = (int)(at - word);
		at = skip_spaces(at);
		if (!length || length > 40 || (*at != ',' && *at != ')')) {
			at = NULL;
			break;
		}
		lstrcpyW(name, L"Se");
		lstrcpynW(name + 2, word, length + 1);
		lstrcatW(name, L"Privilege");
		text = SysAllocString(name);
		if (!set || FAILED(ISWbemPrivilegeSet_AddAsString(set, text, on, &one)))
			at = NULL;
		SysFreeString(text);
		if (one)
			ISWbemPrivilege_Release(one);
	}
	if (set)
		ISWbemPrivilegeSet_Release(set);
	return at && *at ? at + 1 : NULL;
}

/* What braces and brackets say before the place; tells where the place begins, or NULL for what cannot be read. */
static const WCHAR *read_settings(const WCHAR *at, ISWbemSecurity *security)
{
	at = skip_spaces(at);
	if (*at == '{') {
		do {
			const WCHAR *word = at = skip_spaces(at + 1), *value;
			int length, found;
			if (*at == '(') {
				if (!(at = read_privileges(at, security)))
					return NULL;
				at = skip_spaces(at);
				continue;
			}
			for (; *at && *at != '=' && *at != '}' && *at != ','; ++at)
				;
			if (*at != '=')
				return NULL;
			for (length = (int)(at - word); length && word[length - 1] == ' '; --length)
				;
			value = at = skip_spaces(at + 1);
			for (; *at && *at != '}' && *at != ',' && *at != ' '; ++at)
				;
			if (same(word, length, L"impersonationLevel")) {
				if ((found = find_word(impersonations, ARRAYSIZE(impersonations), value, (int)(at - value))) < 0)
					return NULL;
				ISWbemSecurity_put_ImpersonationLevel(security, (WbemImpersonationLevelEnum)found);
			} else if (same(word, length, L"authenticationLevel")) {
				if ((found = find_word(authentications, ARRAYSIZE(authentications), value, (int)(at - value))) < 0)
					return NULL;
				ISWbemSecurity_put_AuthenticationLevel(security, (WbemAuthenticationLevelEnum)found);
			} else if (!same(word, length, L"authority")) {
				return NULL;
			}
			at = skip_spaces(at);
		} while (*at == ',');
		if (*at != '}')
			return NULL;
		at = skip_spaces(at + 1);
	}
	if (*at == '[') {
		if (!(at = StrChrW(at, ']')))
			return NULL;
		at = skip_spaces(at + 1);
	}
	return *at == '!' ? at + 1 : at;
}

/* Whether a path without a colon is of namespaces: those are written with slashes, or are the root. */
static BOOL is_namespace(const WCHAR *path)
{
	const WCHAR *at;
	if (*path == '\\' || *path == '/')
		return TRUE;
	for (at = path; *at && *at != '=' && *at != '"'; ++at)
		if (*at == '\\' || *at == '/')
			return TRUE;
	return !*at && !lstrcmpiW(path, L"root");
}

static HRESULT resolve(const WCHAR *name, IDispatch **out)
{
	IDispatch *security = NULL, *own = NULL;
	services *of = NULL;
	WCHAR *path = NULL, *server = NULL, *space, *object, *at;
	const WCHAR *place;
	HRESULT status = security_of(&security, &own);
	*out = NULL;
	if (FAILED(status))
		return status;
	IDispatch_Release(own);
	if (!(place = read_settings(name, (ISWbemSecurity *)security)))
		status = MK_E_SYNTAX;
	else if (!(path = copy_text(place)))
		status = E_OUTOFMEMORY;
	if (FAILED(status))
		goto done;
	space = object = path;
	for (at = path; *at && *at != ':' && *at != '=' && *at != '"'; ++at)
		;
	if (*at == ':') {
		*at = 0;
		object = at + 1;
	} else if (is_namespace(path)) {
		object = NULL;
	} else {
		space = NULL;
	}
	if (space && (space[0] == '\\' || space[0] == '/') && (space[1] == '\\' || space[1] == '/')) {
		server = space + 2;
		for (space = server; *space && *space != '\\' && *space != '/'; ++space)
			;
		if (*space)
			*space++ = 0;
	}
	while (space && (*space == '\\' || *space == '/'))
		++space;
	status = services_connect(server, space, &of);
	if (SUCCEEDED(status)) {
		of->security = security;
		security = NULL;
		if (object && *object) {
			const BSTR text = SysAllocString(object);
			status = ISWbemServices_Get((ISWbemServices *)of, text, 0, NULL, (ISWbemObject **)out);
			SysFreeString(text);
			thing_Release(of);
		} else {
			*out = (IDispatch *)of;
		}
	}
done:
	if (security)
		IDispatch_Release(security);
	release_memory(path);
	return status;
}

/* ---- the class that reads such names ---- */

static HRESULT WINAPI parser_QueryInterface(IParseDisplayName *face, REFIID riid, void **out);
static ULONG WINAPI parser_AddRef(IParseDisplayName *face) { return 2; }
static ULONG WINAPI parser_Release(IParseDisplayName *face) { return 1; }

static HRESULT WINAPI parser_ParseDisplayName(IParseDisplayName *face, IBindCtx *context, LPOLESTR name, ULONG *eaten, IMoniker **out)
{
	const WCHAR *const rest = name ? StrChrW(name, ':') : NULL;
	IDispatch *found;
	HRESULT status;
	if (!eaten || !out)
		return E_POINTER;
	*eaten = 0;
	*out = NULL;
	if (!rest)
		return MK_E_SYNTAX;
	if (FAILED(status = resolve(rest + 1, &found)))
		return tell(status);
	if (SUCCEEDED(status = CreatePointerMoniker((IUnknown *)found, out)))
		*eaten = (ULONG)lstrlenW(name);
	IDispatch_Release(found);
	return status;
}

static IParseDisplayNameVtbl parser_methods = {parser_QueryInterface, parser_AddRef, parser_Release, parser_ParseDisplayName};
static IParseDisplayName parser = {&parser_methods};

static HRESULT WINAPI factory_QueryInterface(IClassFactory *face, REFIID riid, void **out) { return parser_QueryInterface(&parser, riid, out); }
static ULONG WINAPI factory_AddRef(IClassFactory *face) { return 2; }
static ULONG WINAPI factory_Release(IClassFactory *face) { return 1; }

static HRESULT WINAPI factory_CreateInstance(IClassFactory *face, IUnknown *outer, REFIID riid, void **out)
{
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : parser_QueryInterface(&parser, riid, out);
}

static HRESULT WINAPI factory_LockServer(IClassFactory *face, BOOL lock) { return lock ? InterlockedIncrement(&objects) : InterlockedDecrement(&objects), S_OK; }

static IClassFactoryVtbl factory_methods = {factory_QueryInterface, factory_AddRef, factory_Release, factory_CreateInstance, factory_LockServer};
static IClassFactory factory = {&factory_methods};

static HRESULT WINAPI parser_QueryInterface(IParseDisplayName *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IParseDisplayName) ? (void *)&parser :
		IsEqualGUID(riid, &IID_IClassFactory) ? (void *)&factory : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

HRESULT moniker_class(REFIID riid, void **out) { return parser_QueryInterface(&parser, riid, out); }
