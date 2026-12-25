/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: names shell32.dll makes, completes and compares, the localized names of folders, and the names of new links. */
#include "items.h"

/* ---- texts ---- */

/* The names from before the calls of shlwapi.dll, which the headers turn into those. */
#undef StrNCmpA
#undef StrNCmpW
#undef StrNCmpIA
#undef StrNCmpIW
#undef StrNCpyA
#undef StrCpyNA
#undef StrNCpyW
int WINAPI StrNCmpA(LPCSTR first, LPCSTR second, int count) { return StrCmpNA(first, second, count); }
int WINAPI StrNCmpW(LPCWSTR first, LPCWSTR second, int count) { return StrCmpNW(first, second, count); }
int WINAPI StrNCmpIA(LPCSTR first, LPCSTR second, int count) { return StrCmpNIA(first, second, count); }
int WINAPI StrNCmpIW(LPCWSTR first, LPCWSTR second, int count) { return StrCmpNIW(first, second, count); }
LPSTR WINAPI StrCpyNA(LPSTR out, LPCSTR text, int room)
{
	lstrcpynA(out, text, room);
	return out;
}
LPSTR WINAPI StrNCpyA(LPSTR out, LPCSTR text, int room) { return StrCpyNA(out, text, room); }
LPWSTR WINAPI StrNCpyW(LPWSTR out, LPCWSTR text, int room) { return StrCpyNW(out, text, room); }

/* ---- paths ---- */

/* The whole path of a name, which is taken from the root of the drive the program is at and not from its folder. */
void WINAPI PathQualify(LPWSTR path)
{
	WCHAR made[MAX_PATH], whole[MAX_PATH];
	if (PathIsRelativeW(path) && GetCurrentDirectoryW(MAX_PATH, made) && PathStripToRootW(made) && PathCombineW(whole, made, path)) {
		lstrcpyW(path, whole);
		return;
	}
	const DWORD length = GetFullPathNameW(path, MAX_PATH, made, NULL);
	if (length && length < MAX_PATH)
		lstrcpyW(path, made);
}

/* Whether the file is there, which it may also be with the extension of a program. */
static BOOL there(LPWSTR path, UINT flags)
{
	static const WCHAR *const kinds[] = {L".pif", L".com", L".exe", L".bat", L".lnk", L".cmd"};
	const int length = lstrlenW(path);
	if (PathFileExistsW(path))
		return TRUE;
	if (!(flags & PRF_VERIFYEXISTS) || *PathFindExtensionW(path) || length + 4 >= MAX_PATH)
		return FALSE;
	for (int index = 0; index < ARRAYSIZE(kinds); ++index) {
		if (flags & PRF_DONTFINDLNK && !lstrcmpW(kinds[index], L".lnk"))
			continue;
		lstrcpyW(path + length, kinds[index]);
		if (PathFileExistsW(path))
			return TRUE;
	}
	path[length] = 0;
	return FALSE;
}
