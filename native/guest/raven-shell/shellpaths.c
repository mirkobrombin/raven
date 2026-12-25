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

/* A name alone is looked for in the given folders and where programs are; any other is completed by the first folder. */
int WINAPI PathResolve(LPWSTR path, PZPCWSTR folders, UINT flags)
{
	WCHAR made[MAX_PATH];
	if (PathIsFileSpecW(path)) {
		for (int index = 0; folders && folders[index]; ++index)
			if (PathCombineW(made, folders[index], path) && there(made, flags)) {
				lstrcpyW(path, made);
				return TRUE;
			}
		if (flags & PRF_VERIFYEXISTS && !*PathFindExtensionW(path)) {
			static const WCHAR *const kinds[] = {L".com", L".exe", L".bat", L".cmd"};
			for (int index = 0; index < ARRAYSIZE(kinds); ++index) {
				lstrcpynW(made, path, MAX_PATH - 4);
				lstrcatW(made, kinds[index]);
				if (PathFindOnPathW(made, folders)) {
					lstrcpyW(path, made);
					return TRUE;
				}
			}
		}
		if (PathFindOnPathW(path, folders))
			return TRUE;
		SetLastError(ERROR_FILE_NOT_FOUND);
		return FALSE;
	}
	if (PathIsURLW(path))
		return FALSE;
	if (PathIsRelativeW(path) && flags & PRF_FIRSTDIRDEF && folders && folders[0] && PathCombineW(made, folders[0], path))
		lstrcpyW(path, made);
	else
		PathQualify(path);
	if (!(flags & PRF_VERIFYEXISTS) || there(path, flags))
		return TRUE;
	SetLastError(ERROR_FILE_NOT_FOUND);
	return FALSE;
}

/* The length of a name without the number in brackets at its end. */
static int unnumbered(const WCHAR *name, int length)
{
	int at = length;
	if (at < 4 || name[--at] != L')')
		return length;
	while (at && name[at - 1] >= L'0' && name[at - 1] <= L'9')
		--at;
	return at > 2 && at < length - 1 && name[at - 1] == L'(' && name[at - 2] == L' ' ? at - 2 : length;
}

/* The name of a new file always has a number: the first no file of the folder has. */
BOOL WINAPI PathMakeUniqueName(LPWSTR out, UINT room, LPCWSTR short_name, LPCWSTR long_name, LPCWSTR folder)
{
	WCHAR made[MAX_PATH], name[MAX_PATH + 32], stem[MAX_PATH];
	const WCHAR *const wanted = long_name ? long_name : short_name;
	if (!out || !room)
		return FALSE;
	*out = 0;
	if (!wanted || lstrlenW(wanted) >= MAX_PATH)
		return FALSE;
	const WCHAR *const extension = PathFindExtensionW(wanted);
	lstrcpynW(stem, wanted, unnumbered(wanted, (int)(extension - wanted)) + 1);
	for (int number = 1; number < 10000; ++number) {
		wsprintfW(name, L"%s (%d)%s", stem, number, extension);
		if (lstrlenW(name) >= MAX_PATH || !PathCombineW(made, folder ? folder : L".", name) || (UINT)lstrlenW(made) >= room)
			return FALSE;
		if (!PathFileExistsW(made)) {
			lstrcpyW(out, made);
			return TRUE;
		}
	}
	return FALSE;
}

/* No dialog asks for a name and a password: the folder is there for who may see it, or not. */
BOOL WINAPI SHValidateUNC(HWND owner, LPWSTR path, UINT how)
{
	return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

/* ---- names in the user's language ---- */

static const WCHAR section[] = L".ShellClassInfo", entry[] = L"LocalizedResourceName";
