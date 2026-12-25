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
