/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What users choose of files and folders: the icon out of a file, the program that opens a kind of file, and how a folder looks. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include "measured_lines.h"
#include "shell_choice_answers.inc"

static int (WINAPI *pick_icon)(HWND, WCHAR *, UINT, int *);
static BOOL (WINAPI *object_properties)(HWND, DWORD, LPCWSTR, LPCWSTR);
static WCHAR folder[MAX_PATH];
static int answer_with, waited;

/* The dialog that is open is answered from a timer. */
static BOOL CALLBACK answer(HWND window, LPARAM found)
{
	WCHAR class[32];
	GetClassNameW(window, class, ARRAYSIZE(class));
	if (!lstrcmpW(class, L"#32770") && IsWindowVisible(window)) {
		*(HWND *)found = window;
		return FALSE;
	}
	return TRUE;
}

static void CALLBACK tick(HWND window, UINT message, UINT_PTR id, DWORD time)
{
	HWND dialog = NULL;
	if (++waited > 40)
		return;
	EnumThreadWindows(GetCurrentThreadId(), answer, (LPARAM)&dialog);
	if (dialog && waited > 3)
		PostMessageW(dialog, WM_COMMAND, answer_with, 0);
}

static void icons(void)
{
	static const struct { const WCHAR *file; int index, button; UINT room; } cases[] = {
		{L"%SystemRoot%\\system32\\shell32.dll", 3, IDOK, MAX_PATH}, {L"%SystemRoot%\\system32\\shell32.dll", 3, IDCANCEL, MAX_PATH}, {L"", 0, IDCANCEL, MAX_PATH},
	};
	for (int which = 0; which < ARRAYSIZE(cases); ++which) {
		WCHAR file[MAX_PATH];
		int index = cases[which].index;
		lstrcpyW(file, cases[which].file);
		answer_with = cases[which].button;
		waited = 0;
		const UINT_PTR timer = SetTimer(NULL, 0, 200, tick);
		note("pick %d", pick_icon(NULL, file, cases[which].room, &index));
		KillTimer(NULL, timer);
		note(" index %d", index);
		note(" [%S]", cases[which].file[0] ? file : L"");
		note(" asked %d\n", waited > 3);
	}
}

static void show_settings(const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	char text[1024];
	DWORD got = 0;
	PathCombineW(path, folder, L"desktop.ini");
	note("%S", name);
	note(" folder %x", (int)(GetFileAttributesW(folder) & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)));
	note(" file %x\n", (int)(GetFileAttributesW(path) & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY)));
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return;
	ReadFile(file, text, sizeof(text) - 1, &got, NULL);
	CloseHandle(file);
	/* Bytes past ASCII are told as numbers. */
	for (DWORD at = 0, start = 0; at < got; ++at)
		if (text[at] == '\n' || at + 1 == got) {
			note("  ");
			for (DWORD each = start; each <= at; ++each)
				if (text[each] >= ' ')
					note("%c", text[each]);
				else if (text[each] < 0 || !text[each])
					note("<%x>", (BYTE)text[each]);
			note("\n");
			start = at + 1;
		}
}
