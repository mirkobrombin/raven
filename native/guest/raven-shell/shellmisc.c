/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: small calls of shell32.dll about messages, disks, names of files and variables in a text. */
#include "items.h"
#include <stdarg.h>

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
