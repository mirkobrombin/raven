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
