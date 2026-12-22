/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: lists of dropped or copied files (CF_HDROP), and the data object that carries files between windows. */
#include "items.h"
#include <string.h>

/* The list --------------------------------------------------------------------------------------------------- */

/* The start of the name with that number, counting the names when the number is past them. */
static const BYTE *drop_name(const DROPFILES *drop, UINT wanted, UINT *count)
{
	const BYTE *at = (const BYTE *)drop + drop->pFiles;
	const UINT unit = drop->fWide ? sizeof(WCHAR) : 1;
	for (*count = 0;; ++*count) {
		if (drop->fWide ? !*(const WCHAR *)at : !*at)
			return NULL;
		if (*count == wanted)
			return at;
		at += ((drop->fWide ? lstrlenW((const WCHAR *)at) : lstrlenA((const char *)at)) + 1) * unit;
	}
}

/* The name with that number as UTF-16 of its own, or nothing. */
static WCHAR *drop_text(HDROP handle, UINT index, UINT *count)
{
	const DROPFILES *drop = handle ? GlobalLock(handle) : NULL;
	const BYTE *name;
	WCHAR *text = NULL;
	int length;
	*count = 0;
	if (!drop)
		return NULL;
	if ((name = drop_name(drop, index, count))) {
		length = drop->fWide ? lstrlenW((const WCHAR *)name) + 1 : MultiByteToWideChar(CP_ACP, 0, (const char *)name, -1, NULL, 0);
		if ((text = HeapAlloc(GetProcessHeap(), 0, length * sizeof(WCHAR)))) {
			if (drop->fWide)
				memcpy(text, name, length * sizeof(WCHAR));
			else
				MultiByteToWideChar(CP_ACP, 0, (const char *)name, -1, text, length);
		}
	}
	GlobalUnlock(handle);
	return text;
}

UINT WINAPI DragQueryFileW(HDROP handle, UINT index, LPWSTR out, UINT size)
{
	UINT count;
	WCHAR *name = drop_text(handle, index, &count);
	if (index == 0xffffffff || !name)
		return index == 0xffffffff ? count : 0;
	count = lstrlenW(name);
	if (out && size) {
		lstrcpynW(out, name, size);
		count = lstrlenW(out);
	}
	HeapFree(GetProcessHeap(), 0, name);
	return count;
}

UINT WINAPI DragQueryFileA(HDROP handle, UINT index, LPSTR out, UINT size)
{
	UINT count;
	WCHAR *name = drop_text(handle, index, &count);
	char *narrow;
	if (index == 0xffffffff || !name)
		return index == 0xffffffff ? count : 0;
	count = WideCharToMultiByte(CP_ACP, 0, name, -1, NULL, 0, NULL, NULL);
	if ((narrow = HeapAlloc(GetProcessHeap(), 0, count + 1))) {
		WideCharToMultiByte(CP_ACP, 0, name, -1, narrow, count, NULL, NULL);
		if (out && size)
			lstrcpynA(out, narrow, size);
		HeapFree(GetProcessHeap(), 0, narrow);
	}
	HeapFree(GetProcessHeap(), 0, name);
	return narrow && out && size ? lstrlenA(out) : count - 1;
}

/* Where the files were dropped, and whether that is inside the client area. */
BOOL WINAPI DragQueryPoint(HDROP handle, POINT *point)
{
	const DROPFILES *drop = handle ? GlobalLock(handle) : NULL;
	BOOL inside;
	if (!drop)
		return FALSE;
	*point = drop->pt;
	inside = !drop->fNC;
	GlobalUnlock(handle);
	return inside;
}

void WINAPI DragFinish(HDROP handle)
{
	if (handle)
		GlobalFree(handle);
}

void WINAPI DragAcceptFiles(HWND window, BOOL accept)
{
	const LONG style = GetWindowLongW(window, GWL_EXSTYLE);
	SetWindowLongW(window, GWL_EXSTYLE, accept ? style | WS_EX_ACCEPTFILES : style & ~WS_EX_ACCEPTFILES);
}

/* The data object -------------------------------------------------------------------------------------------- */

BOOL raven_add_path(PathList *list, const WCHAR *path)
{
	const SIZE_T length = lstrlenW(path) + 1;
	if (list->length + length + 1 > list->room) {
		const SIZE_T room = 2 * list->room + length + MAX_PATH;
		WCHAR *text = list->text ? HeapReAlloc(GetProcessHeap(), 0, list->text, room * sizeof(WCHAR)) : HeapAlloc(GetProcessHeap(), 0, room * sizeof(WCHAR));
		if (!text)
			return FALSE;
		list->text = text;
		list->room = room;
	}
	memcpy(list->text + list->length, path, length * sizeof(WCHAR));
	list->length += length;
	list->text[list->length] = 0;
	++list->count;
	return TRUE;
}

/* A format a program put there itself, such as the picture of a drag or the effect it would like. */
typedef struct stored_format {
	struct stored_format *next;
	FORMATETC format;
	STGMEDIUM medium;
} stored_format;

typedef struct {
	IDataObject face;
	LONG references;
	PathList paths;
	IDataObject *inner;
	stored_format *stored;
} files_object;

enum { drop_format, list_format, name_format, narrow_format, own_formats };

static CLIPFORMAT format_number(int index)
{
	static const WCHAR *const names[] = {NULL, L"Shell IDList Array", L"FileNameW", L"FileName"};
	static CLIPFORMAT numbers[own_formats] = {CF_HDROP};
	if (!numbers[index])
		numbers[index] = (CLIPFORMAT)RegisterClipboardFormatW(names[index]);
	return numbers[index];
}

static HGLOBAL global_copy(const void *data, SIZE_T size)
{
	HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, size);
	void *to = handle ? GlobalLock(handle) : NULL;
	if (!to)
		return NULL;
	memcpy(to, data, size);
	GlobalUnlock(handle);
	return handle;
}

static HGLOBAL make_drop(const files_object *self)
{
	const SIZE_T size = (self->paths.length + 1) * sizeof(WCHAR);
	HGLOBAL handle = GlobalAlloc(GHND, sizeof(DROPFILES) + size);
	DROPFILES *drop = handle ? GlobalLock(handle) : NULL;
	if (!drop)
		return NULL;
	drop->pFiles = sizeof(DROPFILES);
	drop->fWide = TRUE;
	memcpy(drop + 1, self->paths.text, size);
	GlobalUnlock(handle);
	return handle;
}

/* CIDA: a count, the place of the folder's list and of each item's, and the lists. The folder is the desktop, whose items name whole paths. */
static HGLOBAL make_lists(const files_object *self)
{
	SIZE_T at = (self->paths.count + 2) * sizeof(UINT), size = at + sizeof(USHORT);
	const WCHAR *path;
	HGLOBAL handle;
	UINT *header, index = 0;
	for (path = self->paths.text; *path; path += lstrlenW(path) + 1)
		size += 4 + lstrlenW(path) * sizeof(WCHAR) + sizeof(USHORT);
	handle = GlobalAlloc(GHND, size);
	header = handle ? GlobalLock(handle) : NULL;
	if (!header)
		return NULL;
	header[0] = self->paths.count;
	header[1] = (UINT)at;
	at += sizeof(USHORT);
	for (path = self->paths.text; *path; path += lstrlenW(path) + 1) {
		PIDLIST_ABSOLUTE list = SHSimpleIDListFromPath(path);
		const UINT length = ILGetSize((PCUIDLIST_RELATIVE)list);
		header[2 + index++] = (UINT)at;
		memcpy((BYTE *)header + at, list, length);
		at += length;
		ILFree((PIDLIST_RELATIVE)list);
	}
	GlobalUnlock(handle);
	return handle;
}

static HGLOBAL make_format(const files_object *self, int index)
{
	char name[MAX_PATH * 3];
	switch (index) {
	case drop_format: return make_drop(self);
	case list_format: return make_lists(self);
	case name_format: return global_copy(self->paths.text, (lstrlenW(self->paths.text) + 1) * sizeof(WCHAR));
	default: return global_copy(name, WideCharToMultiByte(CP_ACP, 0, self->paths.text, -1, name, sizeof name, NULL, NULL));
	}
}

static HRESULT WINAPI files_query(IDataObject *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDataObject) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IDataObject_AddRef(face);
	return S_OK;
}

static ULONG WINAPI files_reference(IDataObject *face) { return InterlockedIncrement(&((files_object *)face)->references); }

static ULONG WINAPI files_release(IDataObject *face)
{
	files_object *self = (files_object *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	while (self->stored) {
		stored_format *entry = self->stored;
		self->stored = entry->next;
		ReleaseStgMedium(&entry->medium);
		HeapFree(GetProcessHeap(), 0, entry);
	}
	if (self->inner)
		IDataObject_Release(self->inner);
	HeapFree(GetProcessHeap(), 0, self->paths.text);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

static stored_format *find_stored(const files_object *self, const FORMATETC *format)
{
	stored_format *entry = self->stored;
	while (entry && (entry->format.cfFormat != format->cfFormat || entry->format.dwAspect != format->dwAspect || entry->format.lindex != format->lindex || !(entry->format.tymed & format->tymed)))
		entry = entry->next;
	return entry;
}

/* The number of a format made from the files, or -1. */
static int own_format(const FORMATETC *format)
{
	for (int index = 0; index < own_formats; ++index)
		if (format->cfFormat == format_number(index) && format->tymed & TYMED_HGLOBAL && format->dwAspect == DVASPECT_CONTENT && format->lindex == -1)
			return index;
	return -1;
}

/* What was stored stays with the object: memory is copied, the rest is lent with a reference on the object that keeps it. */
static HRESULT lend(files_object *self, stored_format *entry, STGMEDIUM *medium)
{
	*medium = entry->medium;
	medium->pUnkForRelease = NULL;
	if (medium->tymed == TYMED_HGLOBAL) {
		const void *data = GlobalLock(entry->medium.hGlobal);
		medium->hGlobal = data ? global_copy(data, GlobalSize(entry->medium.hGlobal)) : NULL;
		GlobalUnlock(entry->medium.hGlobal);
		return medium->hGlobal ? S_OK : E_OUTOFMEMORY;
	}
	if (medium->tymed == TYMED_ISTREAM) {
		IStream_AddRef(medium->pstm);
		return S_OK;
	}
	medium->pUnkForRelease = (IUnknown *)&self->face;
	IDataObject_AddRef(&self->face);
	return S_OK;
}

static HRESULT WINAPI files_get(IDataObject *face, FORMATETC *format, STGMEDIUM *medium)
{
	files_object *self = (files_object *)face;
	stored_format *entry;
	int index;
	if (!format || !medium)
		return E_INVALIDARG;
	memset(medium, 0, sizeof *medium);
	if ((entry = find_stored(self, format)))
		return lend(self, entry, medium);
	if ((index = own_format(format)) >= 0) {
		medium->hGlobal = make_format(self, index);
		medium->tymed = medium->hGlobal ? TYMED_HGLOBAL : TYMED_NULL;
		return medium->hGlobal ? S_OK : E_OUTOFMEMORY;
	}
	return self->inner ? IDataObject_GetData(self->inner, format, medium) : DV_E_FORMATETC;
}

static HRESULT WINAPI files_get_here(IDataObject *face, FORMATETC *format, STGMEDIUM *medium) { return E_NOTIMPL; }

static HRESULT WINAPI files_has(IDataObject *face, FORMATETC *format)
{
	files_object *self = (files_object *)face;
	if (!format)
		return E_INVALIDARG;
	if (find_stored(self, format) || own_format(format) >= 0)
		return S_OK;
	return self->inner ? IDataObject_QueryGetData(self->inner, format) : DV_E_FORMATETC;
}

static HRESULT WINAPI files_canonical(IDataObject *face, FORMATETC *format, FORMATETC *out)
{
	if (!format || !out)
		return E_INVALIDARG;
	*out = *format;
	out->ptd = NULL;
	return DATA_S_SAMEFORMATETC;
}

static HRESULT WINAPI files_set(IDataObject *face, FORMATETC *format, STGMEDIUM *medium, BOOL release)
{
	files_object *self = (files_object *)face;
	stored_format *entry;
	if (!format || !medium)
		return E_INVALIDARG;
	if (!release && medium->tymed != TYMED_HGLOBAL)
		return E_NOTIMPL;
	entry = find_stored(self, format);
	if (entry) {
		ReleaseStgMedium(&entry->medium);
	} else {
		if (!(entry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *entry)))
			return E_OUTOFMEMORY;
		entry->next = self->stored;
		self->stored = entry;
	}
	entry->format = *format;
	entry->format.ptd = NULL;
	entry->medium = *medium;
	if (!release) {
		const void *data = GlobalLock(medium->hGlobal);
		entry->medium.pUnkForRelease = NULL;
		entry->medium.hGlobal = data ? global_copy(data, GlobalSize(medium->hGlobal)) : NULL;
		GlobalUnlock(medium->hGlobal);
	}
	return S_OK;
}

static HRESULT WINAPI files_formats(IDataObject *face, DWORD direction, IEnumFORMATETC **out)
{
	files_object *self = (files_object *)face;
	FORMATETC formats[64];
	ULONG count = 0;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (direction != DATADIR_GET)
		return E_NOTIMPL;
	for (int index = 0; index < own_formats; ++index) {
		const FORMATETC own = {format_number(index), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
		formats[count++] = own;
	}
	for (const stored_format *entry = self->stored; entry && count < ARRAYSIZE(formats); entry = entry->next)
		if (own_format(&entry->format) < 0)
			formats[count++] = entry->format;
	return raven_enum_formats(formats, count, out);
}

static HRESULT WINAPI files_advise(IDataObject *face, FORMATETC *format, DWORD flags, IAdviseSink *sink, DWORD *connection) { return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT WINAPI files_unadvise(IDataObject *face, DWORD connection) { return OLE_E_ADVISENOTSUPPORTED; }
static HRESULT WINAPI files_advises(IDataObject *face, IEnumSTATDATA **out) { return OLE_E_ADVISENOTSUPPORTED; }

static const IDataObjectVtbl files_table = {files_query, files_reference, files_release, files_get, files_get_here, files_has, files_canonical, files_set, files_formats, files_advise, files_unadvise, files_advises};

HRESULT raven_files_object(PathList *paths, IDataObject *inner, REFIID iid, void **out)
{
	files_object *self = paths->count ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self) : NULL;
	HRESULT result;
	*out = NULL;
	if (!self) {
		result = paths->count ? E_OUTOFMEMORY : E_INVALIDARG;
		HeapFree(GetProcessHeap(), 0, paths->text);
		return result;
	}
	self->face.lpVtbl = (IDataObjectVtbl *)&files_table;
	self->references = 1;
	self->paths = *paths;
	if ((self->inner = inner))
		IDataObject_AddRef(inner);
	result = IDataObject_QueryInterface(&self->face, iid, out);
	IDataObject_Release(&self->face);
	return result;
}

/* The paths of items of a folder; without items, the folder itself. */
static HRESULT collect(const WCHAR *base, UINT count, PCUITEMID_CHILD_ARRAY items, PathList *paths)
{
	WCHAR path[MAX_PATH];
	BOOL done = count || raven_add_path(paths, base);
	for (UINT index = 0; index < count && done; ++index)
		done = raven_list_path(base, (PCUIDLIST_RELATIVE)items[index], path, MAX_PATH) && raven_add_path(paths, path);
	if (!done)
		HeapFree(GetProcessHeap(), 0, paths->text);
	return done ? S_OK : E_INVALIDARG;
}

HRESULT raven_bind_items(const WCHAR *base, UINT count, PCUITEMID_CHILD_ARRAY items, REFIID iid, void **out)
{
	PathList paths = {NULL};
	const HRESULT result = collect(base, count, items, &paths);
	return FAILED(result) ? result : raven_files_object(&paths, NULL, iid, out);
}

HRESULT WINAPI SHCreateDataObject(PCIDLIST_ABSOLUTE folder, UINT count, PCUITEMID_CHILD_ARRAY items, IDataObject *inner, REFIID iid, void **out)
{
	WCHAR base[MAX_PATH];
	PathList paths = {NULL};
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!raven_list_path(L"", (PCUIDLIST_RELATIVE)folder, base, MAX_PATH) || (count && !items) || (!count && !base[0]))
		return E_INVALIDARG;
	result = collect(base, count, items, &paths);
	return FAILED(result) ? result : raven_files_object(&paths, inner, iid, out);
}
