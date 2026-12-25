/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: the names of the class MSITStore, which is what follows mk:@ in an address: the file, two colons and the page. The
 * moniker of one is that of its ms-its: address, but it opens the page itself, so it needs no callback in the bind context. */
#include "chm.h"

/* ---- the moniker of a page ---- */

typedef struct {
	IMoniker face;
	LONG references;
	IMoniker *address;
	WCHAR text[1];
} page_name;

static page_name *of(IMoniker *face) { return CONTAINING_RECORD(face, page_name, face); }

static HRESULT WINAPI name_QueryInterface(IMoniker *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IPersist) || IsEqualGUID(riid, &IID_IPersistStream) || IsEqualGUID(riid, &IID_IMoniker)) {
		*out = face;
		IMoniker_AddRef(face);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI name_AddRef(IMoniker *face) { return InterlockedIncrement(&of(face)->references); }

static ULONG WINAPI name_Release(IMoniker *face)
{
	page_name *const self = of(face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IMoniker_Release(self->address);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI name_GetClassID(IMoniker *face, CLSID *id) { return IMoniker_GetClassID(of(face)->address, id); }
static HRESULT WINAPI name_IsDirty(IMoniker *face) { return S_FALSE; }
static HRESULT WINAPI name_Load(IMoniker *face, IStream *from) { return E_NOTIMPL; }
static HRESULT WINAPI name_Save(IMoniker *face, IStream *to, BOOL clear) { return IMoniker_Save(of(face)->address, to, clear); }
static HRESULT WINAPI name_GetSizeMax(IMoniker *face, ULARGE_INTEGER *size) { return IMoniker_GetSizeMax(of(face)->address, size); }

static HRESULT WINAPI name_BindToObject(IMoniker *face, IBindCtx *context, IMoniker *left, REFIID riid, void **out)
{
	return IMoniker_BindToObject(of(face)->address, context, left, riid, out);
}

static HRESULT WINAPI name_BindToStorage(IMoniker *face, IBindCtx *context, IMoniker *left, REFIID riid, void **out)
{
	chm *file;
	const entry *page;
	IStream *stream;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = find_page(of(face)->text, &file, &page)))
		return status;
	status = stream_create(file, page, &stream);
	chm_drop(file);
	if (FAILED(status))
		return status;
	status = IStream_QueryInterface(stream, riid, out);
	IStream_Release(stream);
	return status;
}

static HRESULT WINAPI name_Reduce(IMoniker *face, IBindCtx *context, DWORD how_far, IMoniker **left, IMoniker **reduced)
{
	if (!reduced)
		return E_POINTER;
	*reduced = face;
	IMoniker_AddRef(face);
	return MK_S_REDUCED_TO_SELF;
}

static HRESULT WINAPI name_ComposeWith(IMoniker *face, IMoniker *right, BOOL not_generic, IMoniker **composite)
{
	return IMoniker_ComposeWith(of(face)->address, right, not_generic, composite);
}

static HRESULT WINAPI name_Enum(IMoniker *face, BOOL forward, IEnumMoniker **out) { return IMoniker_Enum(of(face)->address, forward, out); }

static IMonikerVtbl name_methods;

static HRESULT WINAPI name_IsEqual(IMoniker *face, IMoniker *other)
{
	return IMoniker_IsEqual(of(face)->address, other && other->lpVtbl == &name_methods ? of(other)->address : other);
}

static HRESULT WINAPI name_Hash(IMoniker *face, DWORD *hash) { return IMoniker_Hash(of(face)->address, hash); }

static HRESULT WINAPI name_IsRunning(IMoniker *face, IBindCtx *context, IMoniker *left, IMoniker *running)
{
	return IMoniker_IsRunning(of(face)->address, context, left, running);
}

static HRESULT WINAPI name_GetTimeOfLastChange(IMoniker *face, IBindCtx *context, IMoniker *left, FILETIME *time)
{
	return IMoniker_GetTimeOfLastChange(of(face)->address, context, left, time);
}

static HRESULT WINAPI name_Inverse(IMoniker *face, IMoniker **out) { return IMoniker_Inverse(of(face)->address, out); }

static HRESULT WINAPI name_CommonPrefixWith(IMoniker *face, IMoniker *other, IMoniker **out)
{
	return IMoniker_CommonPrefixWith(of(face)->address, other, out);
}

static HRESULT WINAPI name_RelativePathTo(IMoniker *face, IMoniker *other, IMoniker **out)
{
	return IMoniker_RelativePathTo(of(face)->address, other, out);
}

static HRESULT WINAPI name_GetDisplayName(IMoniker *face, IBindCtx *context, IMoniker *left, LPOLESTR *out)
{
	return IMoniker_GetDisplayName(of(face)->address, context, left, out);
}

static HRESULT WINAPI name_ParseDisplayName(IMoniker *face, IBindCtx *context, IMoniker *left, LPOLESTR name, ULONG *eaten, IMoniker **out)
{
	return IMoniker_ParseDisplayName(of(face)->address, context, left, name, eaten, out);
}

static HRESULT WINAPI name_IsSystemMoniker(IMoniker *face, DWORD *kind) { return IMoniker_IsSystemMoniker(of(face)->address, kind); }

static IMonikerVtbl name_methods = {name_QueryInterface, name_AddRef, name_Release, name_GetClassID, name_IsDirty, name_Load, name_Save, name_GetSizeMax,
	name_BindToObject, name_BindToStorage, name_Reduce, name_ComposeWith, name_Enum, name_IsEqual, name_Hash, name_IsRunning, name_GetTimeOfLastChange,
	name_Inverse, name_CommonPrefixWith, name_RelativePathTo, name_GetDisplayName, name_ParseDisplayName, name_IsSystemMoniker};

/* ---- the class ---- */

static HRESULT WINAPI parser_QueryInterface(IParseDisplayName *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IParseDisplayName) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI parser_AddRef(IParseDisplayName *face) { return 2; }

static ULONG WINAPI parser_Release(IParseDisplayName *face) { return 1; }

static HRESULT WINAPI parser_ParseDisplayName(IParseDisplayName *face, IBindCtx *context, LPOLESTR name, ULONG *eaten, IMoniker **out)
{
	static const WCHAR scheme[] = L"ms-its:", own[] = L"@MSITStore:";
	const WCHAR *rest = name;
	page_name *made;
	HRESULT status;
	if (!name || !eaten || !out)
		return E_POINTER;
	*eaten = 0;
	*out = NULL;
	if (!StrCmpNIW(rest, own, lstrlenW(own)))
		rest += lstrlenW(own);
	else if (*rest == ':')
		++rest;
	if (!StrStrW(rest, L"::"))
		return MK_E_SYNTAX;
	if (!(made = allocate(sizeof *made + (lstrlenW(rest) + ARRAYSIZE(scheme)) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &name_methods;
	made->references = 1;
	lstrcpyW(made->text, scheme);
	lstrcatW(made->text, rest);
	if (FAILED(status = CreateURLMoniker(NULL, made->text, &made->address))) {
		release_memory(made);
		return status;
	}
	InterlockedIncrement(&objects);
	*eaten = lstrlenW(name);
	*out = &made->face;
	return S_OK;
}

static IParseDisplayNameVtbl parser_methods = {parser_QueryInterface, parser_AddRef, parser_Release, parser_ParseDisplayName};
static IParseDisplayName parser = {&parser_methods};

HRESULT create_parser(IUnknown *outer, REFIID riid, void **out)
{
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : parser_QueryInterface(&parser, riid, out);
}
