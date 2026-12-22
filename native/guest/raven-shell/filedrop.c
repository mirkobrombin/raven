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
