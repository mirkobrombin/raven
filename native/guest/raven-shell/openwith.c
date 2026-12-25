/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the programs that can open a kind of file, as objects a program lists, and the window a user chooses one in. */
#undef _WIN32_WINNT
#undef NTDDI_VERSION
#define _WIN32_WINNT 0x0a00
#define NTDDI_VERSION 0x0a000000
#include "association.h"
#include "classes.h"
#include "commdlg.h"

typedef struct {
	WCHAR program[MAX_PATH], command[2 * MAX_PATH];
	BOOL recommended;
} choice;

typedef struct {
	choice *rows;
	UINT count, room;
} choices;

/* ---- the programs ---- */

/* The program of a command line, with its whole path when it is found. */
static void program_in(const WCHAR *command, WCHAR *out)
{
	WCHAR name[MAX_PATH];
	const WCHAR stop = *command == '"' ? '"' : ' ';
	int length = 0;
	if (stop == '"')
		++command;
	while (command[length] && command[length] != stop && length < MAX_PATH - 1)
		length++;
	lstrcpynW(name, command, length + 1);
	if (!SearchPathW(NULL, name, L".exe", MAX_PATH, out, NULL))
		lstrcpynW(out, name, MAX_PATH);
}

static void add_command(choices *list, const WCHAR *command, BOOL recommended)
{
	choice row = {.recommended = recommended};
	if (!*command)
		return;
	lstrcpynW(row.command, command, ARRAYSIZE(row.command));
	program_in(command, row.program);
	/* One line for each program, however many classes lead to it. */
	for (UINT index = 0; index < list->count; ++index)
		if (!lstrcmpiW(list->rows[index].program, row.program)) {
			list->rows[index].recommended |= recommended;
			return;
		}
	if (list->count == list->room) {
		const UINT room = list->room ? list->room * 2 : 8;
		choice *const rows = list->rows ? HeapReAlloc(GetProcessHeap(), 0, list->rows, room * sizeof *rows) : HeapAlloc(GetProcessHeap(), 0, room * sizeof *rows);
		if (!rows)
			return;
		list->rows = rows;
		list->room = room;
	}
	list->rows[list->count++] = row;
}

static void add_class(choices *list, const WCHAR *prefix, const WCHAR *class, BOOL recommended)
{
	static const WCHAR rest[] = L"\\shell\\open\\command";
	WCHAR key[2 * MAX_PATH], command[2 * MAX_PATH];
	if (!*class || lstrlenW(prefix) + lstrlenW(class) + (int)ARRAYSIZE(rest) > (int)ARRAYSIZE(key))
		return;
	lstrcpyW(key, prefix);
	lstrcatW(key, class);
	lstrcatW(key, rest);
	if (raven_class_value(key, NULL, command, ARRAYSIZE(command)))
		add_command(list, command, recommended);
}

static HKEY kind_key(const WCHAR *extension, const WCHAR *name)
{
	WCHAR path[MAX_PATH + 32];
	HKEY key = NULL;
	if (lstrlenW(extension) >= MAX_PATH)
		return NULL;
	lstrcpyW(path, extension);
	lstrcatW(path, name);
	return RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key) ? NULL : key;
}

static BOOL is_plain_text(const WCHAR *extension)
{
	static const WCHAR *const kinds[] = {L".txt", L".log", L".ini", L".inf"};
	for (int index = 0; index < ARRAYSIZE(kinds); ++index)
		if (!lstrcmpiW(extension, kinds[index]))
			return TRUE;
	return FALSE;
}

/* First what the kind of file names itself, which is what is recommended for it, then every program that says it opens files. */
static void find_programs(choices *list, const WCHAR *extension, BOOL all)
{
	WCHAR name[MAX_PATH], command[2 * MAX_PATH];
	DWORD size;
	HKEY key;
	if (*extension == '.') {
		if (raven_class_value(extension, NULL, name, ARRAYSIZE(name)))
			add_class(list, L"", name, TRUE);
		if ((key = kind_key(extension, L"\\OpenWithProgids"))) {
			for (DWORD index = 0; size = ARRAYSIZE(name), !RegEnumValueW(key, index, name, &size, NULL, NULL, NULL, NULL); ++index)
				add_class(list, L"", name, TRUE);
			RegCloseKey(key);
		}
		if ((key = kind_key(extension, L"\\OpenWithList"))) {
			for (DWORD index = 0; size = ARRAYSIZE(name), !RegEnumKeyExW(key, index, name, &size, NULL, NULL, NULL, NULL); ++index)
				add_class(list, L"Applications\\", name, TRUE);
			RegCloseKey(key);
		}
	}
	/* The system's own editor needs no entry. */
	const BOOL text = is_plain_text(extension);
	if (text || all) {
		GetSystemDirectoryW(command, MAX_PATH);
		lstrcatW(command, L"\\notepad.exe");
		if (GetFileAttributesW(command) != INVALID_FILE_ATTRIBUTES) {
			lstrcatW(command, L" %1");
			add_command(list, command, text);
		}
	}
	if (all && !RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Applications", 0, KEY_READ, &key)) {
		for (DWORD index = 0; size = ARRAYSIZE(name), !RegEnumKeyExW(key, index, name, &size, NULL, NULL, NULL, NULL); ++index)
			if (RegGetValueW(key, name, L"NoOpenWith", RRF_RT_ANY, NULL, NULL, NULL))
				add_class(list, L"Applications\\", name, FALSE);
		RegCloseKey(key);
	}
}

/* ---- opening ---- */

/* The command with the file in the places kept for it, or after it when there are none. */
static BOOL command_for(const WCHAR *command, const WCHAR *file, WCHAR *out, int room)
{
	const int file_length = lstrlenW(file);
	int length = 0;
	BOOL placed = FALSE;
	for (; *command; ++command) {
		if (*command == '%' && command[1] && StrChrW(L"1lLvV", command[1])) {
			const BOOL quoted = length && out[length - 1] == '"';
			if (length + file_length + 3 > room)
				return FALSE;
			if (!quoted)
				out[length++] = '"';
			lstrcpyW(out + length, file);
			length += file_length;
			if (!quoted)
				out[length++] = '"';
			placed = TRUE;
			++command;
		} else if (*command == '%' && command[1] == '*')
			++command;
		else if (length + 1 < room)
			out[length++] = *command;
		else
			return FALSE;
	}
	if (!placed) {
		if (length + file_length + 4 > room)
			return FALSE;
		out[length++] = ' ';
		out[length++] = '"';
		lstrcpyW(out + length, file);
		length += file_length;
		out[length++] = '"';
	}
	out[length] = 0;
	return TRUE;
}
