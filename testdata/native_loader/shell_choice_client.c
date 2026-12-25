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

static void folders(void)
{
	WCHAR tip[128] = L"What is in here", icon[MAX_PATH] = L"%SystemRoot%\\system32\\shell32.dll", logo[64] = L"logo.bmp";
	CLSID class = {0x11111111, 0x2222, 0x3333, {1, 2, 3, 4, 5, 6, 7, 8}};
	SHFOLDERCUSTOMSETTINGS settings = {.dwSize = sizeof(settings), .dwMask = FCSM_INFOTIP | FCSM_ICONFILE};
	settings.pszInfoTip = tip;
	settings.pszIconFile = icon;
	settings.iIconIndex = 4;
	note("read none %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_READ));
	lstrcpyW(tip, L"What is in here");
	lstrcpyW(icon, L"%SystemRoot%\\system32\\shell32.dll");
	settings.iIconIndex = 4;
	/* What was asked for and not found is taken out of the mask. */
	note("mask %x\n", (int)settings.dwMask);
	note("write nothing %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_FORCEWRITE));
	show_settings(L"nothing");
	settings.dwMask = FCSM_INFOTIP | FCSM_ICONFILE;
	note("write %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_FORCEWRITE));
	show_settings(L"tip and icon");
	lstrcpyW(tip, L"Another");
	settings.dwMask = FCSM_INFOTIP;
	note("write %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_WRITE));
	show_settings(L"written over");
	settings = (SHFOLDERCUSTOMSETTINGS){.dwSize = sizeof(settings), .dwMask = FCSM_CLSID | FCSM_LOGO, .pclsid = &class, .pszLogo = logo};
	note("write %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_FORCEWRITE));
	show_settings(L"class and logo");
	ZeroMemory(tip, sizeof(tip));
	ZeroMemory(icon, sizeof(icon));
	ZeroMemory(&class, sizeof(class));
	settings = (SHFOLDERCUSTOMSETTINGS){.dwSize = sizeof(settings), .dwMask = FCSM_INFOTIP | FCSM_ICONFILE | FCSM_CLSID, .pszInfoTip = tip, .cchInfoTip = ARRAYSIZE(tip), .pszIconFile = icon,
		.cchIconFile = ARRAYSIZE(icon), .pclsid = &class};
	note("read %x", SHGetSetFolderCustomSettings(&settings, folder, FCS_READ));
	note(" mask %x", (int)settings.dwMask);
	note(" [%S]", tip);
	note(" [%S] %d", icon, settings.iIconIndex);
	note(" %x\n", (int)class.Data1);
	/* Nothing in a field takes the setting away. */
	settings = (SHFOLDERCUSTOMSETTINGS){.dwSize = sizeof(settings), .dwMask = FCSM_INFOTIP | FCSM_ICONFILE};
	note("remove %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_FORCEWRITE));
	show_settings(L"without them");
	tip[0] = icon[0] = 0;
	settings = (SHFOLDERCUSTOMSETTINGS){.dwSize = sizeof(settings), .dwMask = FCSM_INFOTIP | FCSM_ICONFILE, .pszInfoTip = tip, .cchInfoTip = ARRAYSIZE(tip), .pszIconFile = icon,
		.cchIconFile = ARRAYSIZE(icon)};
	note("remove %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_FORCEWRITE));
	show_settings(L"with empty texts");
	settings.dwSize = 8;
	note("size %x\n", SHGetSetFolderCustomSettings(&settings, folder, FCS_READ));
}

static void programs(void)
{
	static const WCHAR *const kinds[] = {L".txt", L".ravennone", L"txt"};
	for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind)
		for (int filter = ASSOC_FILTER_NONE; filter <= ASSOC_FILTER_RECOMMENDED; ++filter) {
			IEnumAssocHandlers *all = NULL;
			IAssocHandler *handler = NULL;
			ULONG got = 77;
			int count = 0, recommended = 0, named = 0, shown = 0, placed = 0;
			note("%S %d", kinds[kind], filter);
			note(" %x", SHAssocEnumHandlers(kinds[kind], filter, &all));
			if (!all) {
				note("\n");
				continue;
			}
			while (IEnumAssocHandlers_Next(all, 1, &handler, &got) == S_OK) {
				WCHAR *name = NULL, *ui = NULL, *icon = NULL;
				int index = 0;
				count++;
				named += SUCCEEDED(IAssocHandler_GetName(handler, &name)) && name && *name;
				shown += SUCCEEDED(IAssocHandler_GetUIName(handler, &ui)) && ui && *ui;
				placed += SUCCEEDED(IAssocHandler_GetIconLocation(handler, &icon, &index));
				recommended += IAssocHandler_IsRecommended(handler) == S_OK;
				if (name && StrStrIW(name, L"notepad"))
					note(" notepad");
				CoTaskMemFree(name);
				CoTaskMemFree(ui);
				CoTaskMemFree(icon);
				IAssocHandler_Release(handler);
			}
			note(" some %d all named %d", count > 0, named == count);
			note(" shown %d placed %d", shown == count, placed == count);
			note(" all recommended %d", recommended == count);
			note(" end %d\n", (int)got);
			IEnumAssocHandlers_Release(all);
		}
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	OleInitialize(NULL);
	const HMODULE shell = LoadLibraryW(L"shell32.dll");
	pick_icon = (void *)GetProcAddress(shell, MAKEINTRESOURCEA(62));
	object_properties = (void *)GetProcAddress(shell, MAKEINTRESOURCEA(178));
	GetTempPathW(MAX_PATH, folder);
	PathAppendW(folder, L"raven-shell-choice");
	CreateDirectoryW(folder, NULL);
	note("calls %d %d\n", pick_icon != NULL, object_properties != NULL);
	icons();
	folders();
	programs();
	SetLastError(77);
	note("properties of nothing %d\n", object_properties(NULL, SHOP_FILEPATH, L"C:\\no such file here", NULL));
	WCHAR path[MAX_PATH];
	PathCombineW(path, folder, L"desktop.ini");
	SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
	DeleteFileW(path);
	SetFileAttributesW(folder, FILE_ATTRIBUTE_NORMAL);
	RemoveDirectoryW(folder);
	measured_end();
	return 0;
}
