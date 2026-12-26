/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: small calls of shell32.dll about messages, disks, names of files and variables in a text. */
#include "items.h"
#include <stdarg.h>
#include "library_version.h"

/* ---- messages with values in them ---- */

int WINAPIV ShellMessageBoxW(HINSTANCE module, HWND owner, LPCWSTR text, LPCWSTR title, UINT kind, ...)
{
	WCHAR loaded[1024], name[256];
	WCHAR *said = NULL;
	va_list values;
	if (IS_INTRESOURCE(text))
		text = LoadStringW(module, LOWORD(text), loaded, ARRAYSIZE(loaded)) ? loaded : NULL;
	if (!title && owner && GetWindowTextW(owner, name, ARRAYSIZE(name)))
		title = name;
	else if (IS_INTRESOURCE(title))
		title = LoadStringW(module, LOWORD(title), name, ARRAYSIZE(name)) ? name : NULL;
	if (!text)
		text = L"";
	va_start(values, kind);
	const DWORD made = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_STRING, text, 0, 0, (LPWSTR)&said, 0, &values);
	va_end(values);
	const int answer = MessageBoxW(owner, made ? said : L"", title, kind);
	LocalFree(said);
	return answer;
}

int WINAPIV ShellMessageBoxA(HINSTANCE module, HWND owner, LPCSTR text, LPCSTR title, UINT kind, ...)
{
	char loaded[1024], name[256];
	char *said = NULL;
	va_list values;
	if (IS_INTRESOURCE(text))
		text = LoadStringA(module, LOWORD(text), loaded, ARRAYSIZE(loaded)) ? loaded : NULL;
	if (!title && owner && GetWindowTextA(owner, name, ARRAYSIZE(name)))
		title = name;
	else if (IS_INTRESOURCE(title))
		title = LoadStringA(module, LOWORD(title), name, ARRAYSIZE(name)) ? name : NULL;
	if (!text)
		text = "";
	va_start(values, kind);
	const DWORD made = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_STRING, text, 0, 0, (LPSTR)&said, 0, &values);
	va_end(values);
	const int answer = MessageBoxA(owner, made ? said : "", title, kind);
	LocalFree(said);
	return answer;
}

/* ---- disks ---- */

BOOL WINAPI SHGetDiskFreeSpaceExW(LPCWSTR folder, ULARGE_INTEGER *own, ULARGE_INTEGER *all, ULARGE_INTEGER *left) { return GetDiskFreeSpaceExW(folder, own, all, left); }
BOOL WINAPI SHGetDiskFreeSpaceExA(LPCSTR folder, ULARGE_INTEGER *own, ULARGE_INTEGER *all, ULARGE_INTEGER *left) { return GetDiskFreeSpaceExA(folder, own, all, left); }

/* The kind of the drive with this number, from 0 for A. */
int WINAPI RealDriveType(int drive, BOOL ask_network)
{
	WCHAR root[] = L"A:\\";
	root[0] += (WCHAR)drive;
	return (int)GetDriveTypeW(root);
}

BOOL WINAPI IsLFNDriveW(LPCWSTR path)
{
	WCHAR root[MAX_PATH];
	DWORD longest = 0;
	if (path && *path) {
		lstrcpynW(root, path, MAX_PATH);
		if (!PathStripToRootW(root))
			return TRUE;
		PathAddBackslashW(root);
		path = root;
	} else {
		path = NULL;
	}
	return !GetVolumeInformationW(path, NULL, 0, NULL, &longest, NULL, NULL, 0) || longest > 12;
}

BOOL WINAPI IsLFNDriveA(LPCSTR path)
{
	WCHAR wide[MAX_PATH] = L"";
	if (path)
		MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH);
	return IsLFNDriveW(wide);
}

/* ---- variables in a text ---- */

/* The text is changed in its place when it fits. High in the answer is whether it did, low the letters with their end. */
DWORD WINAPI DoEnvironmentSubstW(LPWSTR text, UINT room)
{
	WCHAR *made = LocalAlloc(LMEM_FIXED, (SIZE_T)room * sizeof(WCHAR));
	const DWORD length = made ? ExpandEnvironmentStringsW(text, made, room) : 0;
	const BOOL fits = length && length <= room;
	if (fits)
		lstrcpyW(text, made);
	LocalFree(made);
	return MAKELONG(fits ? length : room, fits);
}

DWORD WINAPI DoEnvironmentSubstA(LPSTR text, UINT room)
{
	char *made = LocalAlloc(LMEM_FIXED, room);
	const DWORD length = made ? ExpandEnvironmentStringsA(text, made, room) : 0;
	const BOOL fits = length && length <= room;
	if (fits)
		lstrcpyA(text, made);
	LocalFree(made);
	return MAKELONG(fits ? length : room, fits);
}

/* Puts a name with blanks or marks of a command line in quotes. Answers the length it would need when there is no room, and 0
 * otherwise. The last letter goes when only its place is left for the end. */
DWORD WINAPI CheckEscapesW(LPWSTR text, DWORD room)
{
	static const WCHAR marks[] = L" \",;^";
	const DWORD length = (DWORD)lstrlenW(text);
	BOOL marked = FALSE;
	for (DWORD i = 0; i < length; ++i)
		for (const WCHAR *mark = marks; *mark; ++mark)
			marked |= text[i] == *mark;
	if (!marked)
		return 0;
	if (length + 2 > room)
		return length + 2;
	for (DWORD i = length; i--;)
		text[i + 1] = text[i];
	text[0] = L'"';
	if (length + 2 < room)
		text[length + 1] = L'"';
	text[min(length + 2, room - 1)] = 0;
	return 0;
}

DWORD WINAPI CheckEscapesA(LPSTR text, DWORD room)
{
	WCHAR wide[MAX_PATH + 3];
	if (!MultiByteToWideChar(CP_ACP, 0, text, -1, wide, MAX_PATH))
		return 0;
	const DWORD answer = CheckEscapesW(wide, min(room, ARRAYSIZE(wide)));
	if (!answer)
		WideCharToMultiByte(CP_ACP, 0, wide, -1, text, (int)room, NULL, NULL);
	return answer;
}

/* ---- names of files ---- */

/* A name for a file out of any text: a slash becomes a dash, and all else that may not be in one goes away. */
int WINAPI PathCleanupSpec(LPCWSTR folder, LPWSTR name)
{
	int answer = 0;
	WCHAR *out = name;
	for (const WCHAR *at = name; *at; ++at) {
		if (*at == L'/') {
			*out++ = L'-';
			answer |= PCS_REPLACEDCHAR;
		} else if (*at < L' ' || StrChrW(L"\"*:<>?\\|", *at)) {
			answer |= PCS_REMOVEDCHAR;
		} else {
			*out++ = *at;
		}
	}
	*out = 0;
	if (folder && lstrlenW(folder) + 1 + (out - name) >= MAX_PATH)
		return PCS_FATAL | PCS_PATHTOOLONG;
	return answer;
}

void WINAPI PathGetShortPath(LPWSTR path)
{
	WCHAR made[MAX_PATH];
	const DWORD length = GetShortPathNameW(path, made, MAX_PATH);
	if (length && length < MAX_PATH)
		lstrcpyW(path, made);
}

BOOL WINAPI PathIsExe(LPCWSTR path)
{
	static const WCHAR *const kinds[] = {L".exe", L".com", L".pif", L".cmd", L".bat", L".scf", L".scr"};
	const WCHAR *extension = PathFindExtensionW(path);
	for (int i = 0; i < ARRAYSIZE(kinds); ++i)
		if (!lstrcmpiW(extension, kinds[i]))
			return TRUE;
	return FALSE;
}

/* A name no file of the folder has: the wanted one, or that with a number in brackets. */
BOOL WINAPI PathYetAnotherMakeUniqueName(LPWSTR out, LPCWSTR folder, LPCWSTR short_name, LPCWSTR long_name)
{
	WCHAR made[MAX_PATH], name[MAX_PATH];
	const WCHAR *wanted = long_name ? long_name : short_name;
	if (!out || !folder || !wanted || lstrlenW(folder) + lstrlenW(wanted) + 8 >= MAX_PATH || !PathCombineW(made, folder, wanted))
		return FALSE;
	const WCHAR *extension = PathFindExtensionW(wanted);
	lstrcpynW(name, wanted, (int)(extension - wanted) + 1);
	for (int number = 2; PathFileExistsW(made); ++number) {
		WCHAR numbered[MAX_PATH + 16];
		if (number > 9999)
			return FALSE;
		wsprintfW(numbered, L"%s (%d)%s", name, number, extension);
		if (!PathCombineW(made, folder, numbered))
			return FALSE;
	}
	lstrcpyW(out, made);
	return TRUE;
}

/* ---- the length a field takes, by the disk it names a file of ---- */

HRESULT WINAPI SHLimitInputEdit(HWND edit, IShellFolder *folder)
{
	IItemNameLimits *limits;
	WCHAR *valid = NULL, *invalid = NULL;
	int longest = 0;
	HRESULT status = IShellFolder_QueryInterface(folder, &IID_IItemNameLimits, (void **)&limits);
	if (FAILED(status))
		return status;
	status = IItemNameLimits_GetMaxLength(limits, L"", &longest);
	if (SUCCEEDED(status))
		SendMessageW(edit, EM_LIMITTEXT, (WPARAM)longest, 0);
	if (SUCCEEDED(IItemNameLimits_GetValidCharacters(limits, &valid, &invalid))) {
		CoTaskMemFree(valid);
		CoTaskMemFree(invalid);
	}
	IItemNameLimits_Release(limits);
	return status;
}

/* No policy of the kinds the shell knows is set. */
DWORD WINAPI SHRestricted(RESTRICTIONS which) { return 0; }

HRESULT WINAPI ILSaveToStream(IStream *stream, PCUIDLIST_RELATIVE list)
{
	WORD size = (WORD)ILGetSize(list);
	const HRESULT status = IStream_Write(stream, &size, sizeof size, NULL);
	return SUCCEEDED(status) ? IStream_Write(stream, (void *)list, size, NULL) : status;
}

PIDLIST_ABSOLUTE WINAPI ILCreateFromPathA(PCSTR path)
{
	WCHAR wide[MAX_PATH];
	return path && MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH) ? ILCreateFromPathW(wide) : NULL;
}

/* ---- the libraries ---- */

HRESULT WINAPI DllGetVersion(DLLVERSIONINFO *info) { return tell_library_version(info, 10, 0, DLLVER_PLATFORM_NT); }
HRESULT WINAPI ShlwapiDllGetVersion(DLLVERSIONINFO *info) { return tell_library_version(info, 10, 0, DLLVER_PLATFORM_WINDOWS); }
