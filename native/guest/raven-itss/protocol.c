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

static HRESULT WINAPI face_Start(IInternetProtocol *face, LPCWSTR address, IInternetProtocolSink *sink, IInternetBindInfo *binding, DWORD flags,
	HANDLE_PTR reserved)
{
	protocol *const self = CONTAINING_RECORD(face, protocol, face);
	BINDINFO info = {sizeof info};
	DWORD how = 0;
	WCHAR *kind = NULL;
	HRESULT status;
	if (!address || !sink)
		return E_INVALIDARG;
	if (binding && FAILED(status = IInternetBindInfo_GetBindInfo(binding, &how, &info)))
		return status;
	if (binding)
		ReleaseBindInfo(&info);
	chm_drop(self->file);
	self->at = 0;
	status = find_page(address, &self->file, &self->page);
	if (status == INET_E_USE_DEFAULT_PROTOCOLHANDLER)
		return status;
	if (FAILED(status)) {
		IInternetProtocolSink_ReportResult(sink, status, ERROR_FILE_NOT_FOUND, NULL);
		return status;
	}
	IInternetProtocolSink_ReportProgress(sink, BINDSTATUS_DIRECTBIND, NULL);
	if (SUCCEEDED(FindMimeFromData(NULL, self->page->name, NULL, 0, NULL, 0, &kind, 0)) && kind) {
		IInternetProtocolSink_ReportProgress(sink, BINDSTATUS_MIMETYPEAVAILABLE, kind);
		CoTaskMemFree(kind);
	}
	IInternetProtocolSink_ReportData(sink, BSCF_FIRSTDATANOTIFICATION | BSCF_LASTDATANOTIFICATION | BSCF_DATAFULLYAVAILABLE, (ULONG)self->page->size,
		(ULONG)self->page->size);
	IInternetProtocolSink_ReportResult(sink, S_OK, 0, NULL);
	return S_OK;
}

static HRESULT WINAPI face_Continue(IInternetProtocol *face, PROTOCOLDATA *data) { return S_OK; }

static HRESULT WINAPI face_Abort(IInternetProtocol *face, HRESULT reason, DWORD options) { return S_OK; }

static HRESULT WINAPI face_Terminate(IInternetProtocol *face, DWORD options) { return S_OK; }

static HRESULT WINAPI face_Suspend(IInternetProtocol *face) { return E_NOTIMPL; }

static HRESULT WINAPI face_Resume(IInternetProtocol *face) { return E_NOTIMPL; }

static HRESULT WINAPI face_Read(IInternetProtocol *face, void *out, ULONG size, ULONG *got)
{
	protocol *const self = CONTAINING_RECORD(face, protocol, face);
	ULONG done = 0;
	HRESULT status;
	if (got)
		*got = 0;
	if (!self->file)
		return INET_E_DATA_NOT_AVAILABLE;
	status = chm_read(self->file, self->page, self->at, out, size, &done);
	self->at += done;
	if (got)
		*got = done;
	return FAILED(status) ? INET_E_DATA_NOT_AVAILABLE : done ? S_OK : S_FALSE;
}

static HRESULT WINAPI face_Seek(IInternetProtocol *face, LARGE_INTEGER by, DWORD from, ULARGE_INTEGER *at)
{
	protocol *const self = CONTAINING_RECORD(face, protocol, face);
	LONGLONG place;
	if (!self->file)
		return INET_E_DATA_NOT_AVAILABLE;
	place = by.QuadPart + (from == STREAM_SEEK_CUR ? (LONGLONG)self->at : from == STREAM_SEEK_END ? (LONGLONG)self->page->size : 0);
	if (place < 0)
		return E_INVALIDARG;
	self->at = place;
	if (at)
		at->QuadPart = place;
	return S_OK;
}

static HRESULT WINAPI face_LockRequest(IInternetProtocol *face, DWORD options) { return S_OK; }

static HRESULT WINAPI face_UnlockRequest(IInternetProtocol *face) { return S_OK; }

static IInternetProtocolVtbl face_methods = {face_QueryInterface, face_AddRef, face_Release, face_Start, face_Continue, face_Abort, face_Terminate,
	face_Suspend, face_Resume, face_Read, face_Seek, face_LockRequest, face_UnlockRequest};

/* ---- IInternetProtocolInfo: how addresses in a page join with its own ---- */

static HRESULT WINAPI info_QueryInterface(IInternetProtocolInfo *face, REFIID riid, void **out)
{
	return IUnknown_QueryInterface(CONTAINING_RECORD(face, protocol, info)->outer, riid, out);
}

static ULONG WINAPI info_AddRef(IInternetProtocolInfo *face) { return IUnknown_AddRef(CONTAINING_RECORD(face, protocol, info)->outer); }

static ULONG WINAPI info_Release(IInternetProtocolInfo *face) { return IUnknown_Release(CONTAINING_RECORD(face, protocol, info)->outer); }

static HRESULT give_text(const WCHAR *text, WCHAR *out, DWORD size, DWORD *used)
{
	const DWORD needed = lstrlenW(text) + 1;
	if (used)
		*used = needed;
	if (needed > size)
		return S_FALSE;
	lstrcpyW(out, text);
	return S_OK;
}

static HRESULT WINAPI info_ParseUrl(IInternetProtocolInfo *face, LPCWSTR address, PARSEACTION action, DWORD flags, LPWSTR out, DWORD size, DWORD *used,
	DWORD reserved)
{
	switch (action) {
	case PARSE_CANONICALIZE:
		return give_text(address, out, size, used);
	case PARSE_SECURITY_URL: {
		/* A page is trusted as much as the file it lies in. */
		const WCHAR *const rest = after_scheme(address), *const inside = rest ? page_of(rest) : NULL;
		WCHAR path[MAX_PATH], full[MAX_PATH], whole[MAX_PATH + 16], *part;
		DWORD length = ARRAYSIZE(whole);
		if (!inside || inside - rest > MAX_PATH)
			return E_INVALIDARG;
		lstrcpynW(path, rest, (int)(inside - 1 - rest));
		UrlUnescapeW(path, NULL, NULL, URL_UNESCAPE_INPLACE | URL_UNESCAPE_AS_UTF8);
		if (!GetFullPathNameW(path, MAX_PATH, full, &part) || FAILED(UrlCreateFromPathW(full, whole, &length, 0)))
			return E_INVALIDARG;
		return give_text(whole, out, size, used);
	}
	default:
		return INET_E_DEFAULT_ACTION;
	}
}

static BOOL has_scheme(const WCHAR *address)
{
	const WCHAR *at = address;
	while (IsCharAlphaNumericW(*at) || *at == '-' || *at == '+' || *at == '.')
		++at;
	/* One letter is a drive. */
	return *at == ':' && at - address > 1;
}

static HRESULT WINAPI info_CombineUrl(IInternetProtocolInfo *face, LPCWSTR base, LPCWSTR relative, DWORD flags, LPWSTR out, DWORD size, DWORD *used,
	DWORD reserved)
{
	const WCHAR *const file = after_scheme(base), *const page = file ? page_of(file) : NULL, *other, *end, *at;
	WCHAR *made;
	HRESULT status;
	if (!page)
		return INET_E_USE_DEFAULT_PROTOCOLHANDLER;
	if (!(made = allocate((lstrlenW(base) + lstrlenW(relative) + 3) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	if ((other = after_scheme(relative))) {
		/* Another help file named without its folder lies beside this one. */
		const WCHAR *const inside = page_of(other);
		BOOL bare = inside != NULL;
		for (at = other; bare && at < inside - 2; ++at)
			bare = *at != '\\' && *at != '/' && *at != ':';
		for (end = file, at = file; at < page - 2; ++at)
			if (*at == '\\' || *at == '/')
				end = at + 1;
		if (bare)
			lstrcpynW(made, base, (int)(end - base) + 1);
		lstrcatW(made, bare ? other : relative);
	} else if (has_scheme(relative)) {
		lstrcpyW(made, relative);
	} else {
		WCHAR *name;
		for (end = page; *end && *end != '#' && (*relative == '#' || *end != '?'); ++end)
			;
		if (*relative == '/' || *relative == '\\')
			end = page;
		else if (*relative && *relative != '#' && *relative != '?')
			while (end > page && end[-1] != '/' && end[-1] != '\\')
				--end;
		lstrcpynW(made, base, (int)(end - base) + 1);
		name = made + (page - base);
		if (end == page && *relative != '/' && *relative != '\\')
			lstrcatW(made, L"/");
		lstrcatW(made, relative);
		/* Steps up are taken in the name alone, not in what follows it. */
		for (at = name; *at && *at != '#' && *at != '?'; ++at)
			;
		{
			WCHAR *const tail = StrDupW(at);
			if (!tail) {
				release_memory(made);
				return E_OUTOFMEMORY;
			}
			*(WCHAR *)at = 0;
			straighten(name);
			lstrcatW(made, tail);
			LocalFree(tail);
		}
	}
	status = give_text(made, out, size, used);
	release_memory(made);
	return status;
}

static HRESULT WINAPI info_CompareUrl(IInternetProtocolInfo *face, LPCWSTR left, LPCWSTR right, DWORD flags)
{
	const WCHAR *const first = after_scheme(left), *const second = after_scheme(right);
	return first && second && !lstrcmpiW(first, second) ? S_OK : S_FALSE;
}

static HRESULT WINAPI info_QueryInfo(IInternetProtocolInfo *face, LPCWSTR address, QUERYOPTION option, DWORD flags, void *out, DWORD size, DWORD *used,
	DWORD reserved)
{
	return INET_E_QUERYOPTION_UNKNOWN;
}

static IInternetProtocolInfoVtbl info_methods = {info_QueryInterface, info_AddRef, info_Release, info_ParseUrl, info_CombineUrl, info_CompareUrl,
	info_QueryInfo};

HRESULT create_protocol(IUnknown *outer, REFIID riid, void **out)
{
	protocol *self;
	HRESULT status;
	*out = NULL;
	if (outer && !IsEqualGUID(riid, &IID_IUnknown))
		return CLASS_E_NOAGGREGATION;
	if (!(self = allocate(sizeof *self)))
		return E_OUTOFMEMORY;
	self->inner.lpVtbl = &inner_methods;
	self->face.lpVtbl = &face_methods;
	self->info.lpVtbl = &info_methods;
	self->references = 1;
	self->outer = outer ? outer : &self->inner;
	InterlockedIncrement(&objects);
	status = inner_QueryInterface(&self->inner, riid, out);
	inner_Release(&self->inner);
	return status;
}
