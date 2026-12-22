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
