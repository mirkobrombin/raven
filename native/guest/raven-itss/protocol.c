/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: addresses of pages in compiled help files, its:, ms-its: and mk:@MSITStore:, and the protocol that reads them. */
#include "chm.h"

typedef struct {
	IUnknown inner;
	IInternetProtocol face;
	IInternetProtocolInfo info;
	IUnknown *outer;
	LONG references;
	chm *file;
	const entry *page;
	ULONGLONG at;
} protocol;

/* The part of an address after its scheme, or NULL when it is none of these. */
static const WCHAR *after_scheme(const WCHAR *address)
{
	static const WCHAR *const schemes[] = {L"ms-its:", L"its:", L"ms-itss:", L"mk:@MSITStore:"};
	int index;
	for (index = 0; index < (int)ARRAYSIZE(schemes); ++index)
		if (!StrCmpNIW(address, schemes[index], lstrlenW(schemes[index])))
			return address + lstrlenW(schemes[index]);
	return NULL;
}

/* Two colons part the file from the page within it. */
static const WCHAR *page_of(const WCHAR *address)
{
	const WCHAR *const found = StrStrW(address, L"::");
	return found ? found + 2 : NULL;
}

/* Takes the steps up and the empty ones out of a page's name. */
static void straighten(WCHAR *name)
{
	WCHAR *from = name, *to = name;
	while (*from) {
		const WCHAR *const end = StrChrW(from + 1, '/');
		const int length = end ? (int)(end - from) : lstrlenW(from);
		if (length == 3 && from[1] == '.' && from[2] == '.') {
			while (to > name && *--to != '/')
				;
			if (!end)
				*to++ = '/';
		} else if (length == 2 && from[1] == '.') {
			if (!end)
				*to++ = '/';
		} else {
			MoveMemory(to, from, length * sizeof *to);
			to += length;
		}
		from += length;
	}
	*to = 0;
}

HRESULT find_page(const WCHAR *address, chm **file, const entry **page)
{
	const WCHAR *rest = after_scheme(address), *inside;
	WCHAR *copy, *name, path[MAX_PATH], *part;
	int length;
	HRESULT status;
	*file = NULL;
	*page = NULL;
	if (!rest || !(inside = page_of(rest)))
		return INET_E_USE_DEFAULT_PROTOCOLHANDLER;
	length = lstrlenW(rest);
	if (!(copy = allocate((length + 2) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	CopyMemory(copy, rest, (inside - 2 - rest) * sizeof(WCHAR));
	UrlUnescapeW(copy, NULL, NULL, URL_UNESCAPE_INPLACE | URL_UNESCAPE_AS_UTF8);
	if (!GetFullPathNameW(copy, MAX_PATH, path, &part))
		status = INET_E_RESOURCE_NOT_FOUND;
	else
		status = chm_open(path, NULL, file);
	if (SUCCEEDED(status)) {
		/* A page is named from the root, whether the address says so or not. */
		name = copy;
		*name = '/';
		lstrcpyW(name + (*inside != '/' && *inside != '\\'), inside);
		*name = '/';
		for (part = name; *part && *part != '#' && *part != '?'; ++part)
			if (*part == '\\')
				*part = '/';
		*part = 0;
		straighten(name);
		if (!(*page = chm_find(*file, name))) {
			UrlUnescapeW(name, NULL, NULL, URL_UNESCAPE_INPLACE | URL_UNESCAPE_AS_UTF8);
			*page = chm_find(*file, name);
		}
	}
	release_memory(copy);
	if (*page)
		return S_OK;
	chm_drop(*file);
	*file = NULL;
	return status == E_OUTOFMEMORY ? status : INET_E_RESOURCE_NOT_FOUND;
}

/* ---- the object itself, which a binding may hold inside its own ---- */

static HRESULT WINAPI inner_QueryInterface(IUnknown *face, REFIID riid, void **out)
{
	protocol *const self = CONTAINING_RECORD(face, protocol, inner);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualGUID(riid, &IID_IUnknown))
		*out = &self->inner;
	else if (IsEqualGUID(riid, &IID_IInternetProtocolRoot) || IsEqualGUID(riid, &IID_IInternetProtocol))
		*out = &self->face;
	else if (IsEqualGUID(riid, &IID_IInternetProtocolInfo))
		*out = &self->info;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}

static ULONG WINAPI inner_AddRef(IUnknown *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, protocol, inner)->references); }

static ULONG WINAPI inner_Release(IUnknown *face)
{
	protocol *const self = CONTAINING_RECORD(face, protocol, inner);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		chm_drop(self->file);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static IUnknownVtbl inner_methods = {inner_QueryInterface, inner_AddRef, inner_Release};

/* ---- IInternetProtocol ---- */

static HRESULT WINAPI face_QueryInterface(IInternetProtocol *face, REFIID riid, void **out)
{
	return IUnknown_QueryInterface(CONTAINING_RECORD(face, protocol, face)->outer, riid, out);
}

static ULONG WINAPI face_AddRef(IInternetProtocol *face) { return IUnknown_AddRef(CONTAINING_RECORD(face, protocol, face)->outer); }

static ULONG WINAPI face_Release(IInternetProtocol *face) { return IUnknown_Release(CONTAINING_RECORD(face, protocol, face)->outer); }
