/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The editor of what a file says of itself. It opens and describes files; changes to them are refused. */
#include "wmvcore.h"

/* The headers only have the first version of the interface. */
typedef struct IWMMetadataEditor2 IWMMetadataEditor2;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(IWMMetadataEditor2 *, REFIID, void **);
	ULONG (WINAPI *AddRef)(IWMMetadataEditor2 *);
	ULONG (WINAPI *Release)(IWMMetadataEditor2 *);
	HRESULT (WINAPI *Open)(IWMMetadataEditor2 *, const WCHAR *);
	HRESULT (WINAPI *Close)(IWMMetadataEditor2 *);
	HRESULT (WINAPI *Flush)(IWMMetadataEditor2 *);
	HRESULT (WINAPI *OpenEx)(IWMMetadataEditor2 *, const WCHAR *, DWORD, DWORD);
} IWMMetadataEditor2Vtbl;
struct IWMMetadataEditor2 {
	const IWMMetadataEditor2Vtbl *lpVtbl;
};
static const GUID second_editor = {0x203cffe3, 0x2e18, 0x4fdf, {0xb5, 0x9d, 0x6e, 0x71, 0x53, 0x05, 0x34, 0xcf}};

typedef struct {
	IWMMetadataEditor2 face;
	LONG references;
	film film;
} editor;

static HRESULT WINAPI editor_query(IWMMetadataEditor2 *face, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IWMMetadataEditor) || same(iid, &second_editor) ? (void *)face :
		same(iid, &IID_IWMReaderTimecode) ? NULL : film_face(&((editor *)face)->film, iid);
	if (!*out)
		return E_NOINTERFACE;
	face->lpVtbl->AddRef(face);
	return S_OK;
}
static ULONG WINAPI editor_reference(IWMMetadataEditor2 *face) { return (ULONG)InterlockedIncrement(&((editor *)face)->references); }
static ULONG WINAPI editor_release(IWMMetadataEditor2 *face)
{
	editor *const self = (editor *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		close_film(&self->film);
		LocalFree(self);
	}
	return (ULONG)left;
}
static HRESULT WINAPI editor_open(IWMMetadataEditor2 *face, const WCHAR *name) { return name ? open_film(&((editor *)face)->film, name, NULL) : E_INVALIDARG; }
static HRESULT WINAPI editor_open_ex(IWMMetadataEditor2 *face, const WCHAR *name, DWORD access, DWORD sharing) { return editor_open(face, name); }
static HRESULT WINAPI editor_close(IWMMetadataEditor2 *face)
{
	film *const self = &((editor *)face)->film;
	if (!self->opened)
		return NS_E_INVALID_REQUEST;
	close_film(self);
	return S_OK;
}
static HRESULT WINAPI editor_flush(IWMMetadataEditor2 *face) { return ((editor *)face)->film.opened ? S_OK : NS_E_INVALID_REQUEST; }
static const IWMMetadataEditor2Vtbl editor_table = {editor_query, editor_reference, editor_release, editor_open, editor_close, editor_flush, editor_open_ex};

HRESULT make_editor(IWMMetadataEditor **out)
{
	editor *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &editor_table;
	self->references = 1;
	begin_film(&self->film, (IUnknown *)&self->face);
	*out = (IWMMetadataEditor *)&self->face;
	return S_OK;
}
