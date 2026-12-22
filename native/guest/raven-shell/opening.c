/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: who opens a document, opening it, showing it in its folder, and the recycle bin. */
#include "items.h"
#include <commoncontrols.h>

static BOOL widen(const char *text, WCHAR *out, int size)
{
	out[0] = 0;
	return !text || MultiByteToWideChar(CP_ACP, 0, text, -1, out, size);
}

/* Who opens a document --------------------------------------------------------------------------------------- */

static BOOL class_value(const WCHAR *key, WCHAR *out, DWORD characters)
{
	DWORD size = characters * sizeof(WCHAR);
	out[0] = 0;
	return !RegGetValueW(HKEY_CLASSES_ROOT, key, NULL, RRF_RT_REG_SZ, NULL, out, &size) && out[0];
}

/* The program of a command line: what its quotes hold, or the text up to the first blank after ".exe" or at all. */
static void program_of(const WCHAR *command, WCHAR *out)
{
	const WCHAR stop = *command == L'"' ? L'"' : L' ';
	UINT length = 0;
	if (stop == L'"')
		++command;
	for (; *command && *command != stop && length < MAX_PATH - 1; ++command)
		out[length++] = *command;
	out[length] = 0;
}

static BOOL command_of(const WCHAR *class, WCHAR *out)
{
	WCHAR key[MAX_PATH + 32];
	if (lstrlenW(class) > MAX_PATH)
		return FALSE;
	lstrcpyW(key, class);
	lstrcatW(key, L"\\shell\\open\\command");
	return class_value(key, out, 2 * MAX_PATH);
}

HINSTANCE WINAPI FindExecutableW(LPCWSTR file, LPCWSTR directory, LPWSTR out)
{
	WCHAR path[MAX_PATH], command[2 * MAX_PATH], class[MAX_PATH];
	const WCHAR *extension = NULL, *at;
	DWORD kind;
	if (out)
		*out = 0;
	if (!file || !out)
		return (HINSTANCE)SE_ERR_FNF;
	if (!SearchPathW(directory, file, NULL, MAX_PATH, path, NULL) && !SearchPathW(NULL, file, L".exe", MAX_PATH, path, NULL))
		return (HINSTANCE)SE_ERR_FNF;
	if (GetBinaryTypeW(path, &kind)) {
		copy_text(out, MAX_PATH, path);
		return (HINSTANCE)33;
	}
	for (at = file_part(path); *at; ++at)
		if (*at == L'.')
			extension = at;
	if (!extension || (!command_of(extension, command) && (!class_value(extension, class, MAX_PATH) || !command_of(class, command))))
		return (HINSTANCE)SE_ERR_NOASSOC;
	program_of(command, class);
	if (!SearchPathW(NULL, class, L".exe", MAX_PATH, out, NULL))
		copy_text(out, MAX_PATH, class);
	return (HINSTANCE)33;
}

HINSTANCE WINAPI FindExecutableA(LPCSTR file, LPCSTR directory, LPSTR out)
{
	WCHAR name[MAX_PATH], folder[MAX_PATH], found[MAX_PATH];
	HINSTANCE result;
	if (!file || !out || !widen(file, name, MAX_PATH) || !widen(directory, folder, MAX_PATH))
		return (HINSTANCE)SE_ERR_FNF;
	result = FindExecutableW(name, folder[0] ? folder : NULL, found);
	if (!WideCharToMultiByte(CP_ACP, 0, found, -1, out, MAX_PATH, NULL, NULL))
		*out = 0;
	return result;
}

/* Opening ---------------------------------------------------------------------------------------------------- */

static WCHAR *task_wide(const char *text)
{
	const int length = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
	WCHAR *copy = length ? HeapAlloc(GetProcessHeap(), 0, length * sizeof(WCHAR)) : NULL;
	if (copy)
		MultiByteToWideChar(CP_ACP, 0, text, -1, copy, length);
	return copy;
}
