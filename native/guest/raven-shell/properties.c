/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the windows that tell what a file, a folder, a drive or several of them are. */
#include "items.h"
#include "commdlg.h"

enum { ID_READ_ONLY = 101, ID_HIDDEN };

typedef struct {
	WCHAR path[MAX_PATH], title[MAX_PATH + 16], names[1024], values[1536];
	DWORD attributes;
	BOOL several;
} facts;

static void add_fact(facts *what, const WCHAR *name, const WCHAR *value)
{
	const int name_length = lstrlenW(what->names), value_length = lstrlenW(what->values);
	if (name_length + lstrlenW(name) + 3 > (int)ARRAYSIZE(what->names) || value_length + lstrlenW(value) + 3 > (int)ARRAYSIZE(what->values))
		return;
	wsprintfW(what->names + name_length, L"%s\n", name);
	lstrcpyW(what->values + value_length, value);
	lstrcatW(what->values, L"\n");
}

static void add_size(facts *what, const WCHAR *name, ULONGLONG size)
{
	WCHAR text[64];
	if (StrFormatByteSizeW(size, text, ARRAYSIZE(text)))
		add_fact(what, name, text);
}

static void add_time(facts *what, const WCHAR *name, const FILETIME *time)
{
	FILETIME local;
	SYSTEMTIME moment;
	WCHAR date[80], clock[80], text[168];
	if ((!time->dwLowDateTime && !time->dwHighDateTime) || !FileTimeToLocalFileTime(time, &local) || !FileTimeToSystemTime(&local, &moment) ||
		!GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &moment, NULL, date, ARRAYSIZE(date)) ||
		!GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &moment, NULL, clock, ARRAYSIZE(clock)))
		return;
	wsprintfW(text, L"%s, %s", date, clock);
	add_fact(what, name, text);
}

/* What is below a folder; links are counted and not followed. */
static void walk(const WCHAR *folder, ULONGLONG *size, DWORD *files, DWORD *folders)
{
	WCHAR path[MAX_PATH];
	WIN32_FIND_DATAW found;
	if (lstrlenW(folder) + 3 > MAX_PATH)
		return;
	join_path(path, MAX_PATH, folder, L"*");
	const HANDLE search = FindFirstFileW(path, &found);
	if (search == INVALID_HANDLE_VALUE)
		return;
	do {
		if (!lstrcmpW(found.cFileName, L".") || !lstrcmpW(found.cFileName, L".."))
			continue;
		if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
			++*files;
			*size += (ULONGLONG)found.nFileSizeHigh << 32 | found.nFileSizeLow;
			continue;
		}
		++*folders;
		if (!(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && lstrlenW(folder) + lstrlenW(found.cFileName) + 2 < MAX_PATH) {
			join_path(path, MAX_PATH, folder, found.cFileName);
			walk(path, size, files, folders);
		}
	} while (FindNextFileW(search, &found));
	FindClose(search);
}

static void add_contents(facts *what, ULONGLONG size, DWORD files, DWORD folders)
{
	WCHAR text[64];
	add_size(what, L"Size:", size);
	wsprintfW(text, L"%u files, %u folders", files, folders);
	add_fact(what, L"Contains:", text);
}

static BOOL learn(facts *what, const WCHAR *path)
{
	WIN32_FILE_ATTRIBUTE_DATA data;
	ULARGE_INTEGER available, total;
	SHFILEINFOW shown;
	if (lstrlenW(path) >= MAX_PATH || !GetFileAttributesExW(path, GetFileExInfoStandard, &data))
		return FALSE;
	lstrcpyW(what->path, path);
	what->attributes = data.dwFileAttributes;
	const BOOL named = SHGetFileInfoW(path, 0, &shown, sizeof shown, SHGFI_DISPLAYNAME | SHGFI_TYPENAME) != 0;
	wsprintfW(what->title, L"%s Properties", named ? shown.szDisplayName : file_part(path));
	add_fact(what, L"Name:", named ? shown.szDisplayName : file_part(path));
	if (named)
		add_fact(what, L"Type:", shown.szTypeName);
	if (PathIsRootW(path)) {
		if (GetDiskFreeSpaceExW(path, &available, &total, NULL)) {
			add_size(what, L"Used space:", total.QuadPart - available.QuadPart);
			add_size(what, L"Free space:", available.QuadPart);
			add_size(what, L"Capacity:", total.QuadPart);
		}
		return TRUE;
	}
	WCHAR folder[MAX_PATH];
	lstrcpyW(folder, path);
	PathRemoveFileSpecW(folder);
	add_fact(what, L"Location:", folder);
	if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
		ULONGLONG size = 0;
		DWORD files = 0, folders = 0;
		walk(path, &size, &files, &folders);
		add_contents(what, size, files, folders);
	} else
		add_size(what, L"Size:", (ULONGLONG)data.nFileSizeHigh << 32 | data.nFileSizeLow);
	add_time(what, L"Created:", &data.ftCreationTime);
	add_time(what, L"Modified:", &data.ftLastWriteTime);
	add_time(what, L"Accessed:", &data.ftLastAccessTime);
	return TRUE;
}

static INT_PTR CALLBACK facts_proc(HWND dialog, UINT message, WPARAM first, LPARAM second)
{
	const facts *what = (const facts *)GetWindowLongPtrW(dialog, DWLP_USER);
	if (message == WM_INITDIALOG) {
		what = (const facts *)second;
		SetWindowLongPtrW(dialog, DWLP_USER, second);
		CheckDlgButton(dialog, ID_READ_ONLY, what->attributes & FILE_ATTRIBUTE_READONLY ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(dialog, ID_HIDDEN, what->attributes & FILE_ATTRIBUTE_HIDDEN ? BST_CHECKED : BST_UNCHECKED);
		return TRUE;
	}
	if (message != WM_COMMAND || (LOWORD(first) != IDOK && LOWORD(first) != IDCANCEL))
		return FALSE;
	if (LOWORD(first) == IDOK && !what->several && !PathIsRootW(what->path)) {
		DWORD wanted = what->attributes & ~(FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN);
		wanted |= IsDlgButtonChecked(dialog, ID_READ_ONLY) ? FILE_ATTRIBUTE_READONLY : 0;
		wanted |= IsDlgButtonChecked(dialog, ID_HIDDEN) ? FILE_ATTRIBUTE_HIDDEN : 0;
		if (wanted != what->attributes && !SetFileAttributesW(what->path, wanted)) {
			MessageBoxW(dialog, L"The attributes of this item could not be changed.", what->title, MB_OK | MB_ICONERROR);
			return TRUE;
		}
	}
	EndDialog(dialog, LOWORD(first));
	return TRUE;
}

/* The window lives on a thread of its own, since the calls return while it is open. */
static DWORD WINAPI show_facts(void *parameter)
{
	facts *what = parameter;
	Template *const made = ALLOC(sizeof *made);
	if (made) {
		template_begin(made, what->title, 230, 168);
		template_item(made, CLASS_STATIC, what->names, 100, SS_LEFT | SS_NOPREFIX, 7, 9, 52, 110);
		template_item(made, CLASS_STATIC, what->values, 100, SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 62, 9, 161, 110);
		if (!what->several && !PathIsRootW(what->path)) {
			template_item(made, CLASS_BUTTON, L"&Read-only", ID_READ_ONLY, BS_AUTOCHECKBOX | WS_TABSTOP, 62, 126, 60, 10);
			template_item(made, CLASS_BUTTON, L"&Hidden", ID_HIDDEN, BS_AUTOCHECKBOX | WS_TABSTOP, 130, 126, 60, 10);
		}
		template_item(made, CLASS_BUTTON, L"OK", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP, 119, 147, 50, 14);
		template_item(made, CLASS_BUTTON, L"Cancel", IDCANCEL, WS_TABSTOP, 173, 147, 50, 14);
		DialogBoxIndirectParamW(GetModuleHandleW(NULL), (const DLGTEMPLATE *)made->words, NULL, facts_proc, (LPARAM)what);
		FREE(made);
	}
	FREE(what);
	return 0;
}

static BOOL open_facts(facts *what)
{
	const HANDLE thread = CreateThread(NULL, 0, show_facts, what, 0, NULL);
	if (!thread) {
		FREE(what);
		return FALSE;
	}
	CloseHandle(thread);
	return TRUE;
}

/* A printer has no window of properties here. */
BOOL WINAPI SHObjectProperties(HWND window, DWORD kind, PCWSTR name, PCWSTR page)
{
	facts *const what = name && kind & (SHOP_FILEPATH | SHOP_VOLUMEGUID) ? ALLOC(sizeof *what) : NULL;
	if (!what)
		return FALSE;
	if (!learn(what, name)) {
		FREE(what);
		return FALSE;
	}
	return open_facts(what);
}

HRESULT WINAPI SHMultiFileProperties(IDataObject *data, DWORD flags)
{
	IShellItemArray *items = NULL;
	ULONGLONG size = 0;
	DWORD count = 0, files = 0, folders = 0;
	WCHAR path[MAX_PATH];
	HRESULT status = data ? SHCreateShellItemArrayFromDataObject(data, &IID_IShellItemArray, (void **)&items) : E_INVALIDARG;
	if (FAILED(status))
		return status;
	facts *const what = ALLOC(sizeof *what);
	if (what)
		IShellItemArray_GetCount(items, &count);
	for (DWORD index = 0; index < count; ++index) {
		IShellItem *item = NULL;
		WIN32_FILE_ATTRIBUTE_DATA found;
		if (FAILED(IShellItemArray_GetItemAt(items, index, &item)))
			continue;
		if (SUCCEEDED(raven_item_path(item, path)) && GetFileAttributesExW(path, GetFileExInfoStandard, &found)) {
			if (count == 1)
				learn(what, path);
			else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
				++folders;
				walk(path, &size, &files, &folders);
			} else {
				++files;
				size += (ULONGLONG)found.nFileSizeHigh << 32 | found.nFileSizeLow;
			}
		}
		IShellItem_Release(item);
	}
	IShellItemArray_Release(items);
	if (!what)
		return E_OUTOFMEMORY;
	if (count != 1) {
		what->several = TRUE;
		lstrcpyW(what->title, L"Properties");
		add_contents(what, size, files, folders);
	} else if (!*what->path) {
		FREE(what);
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	}
	return open_facts(what) ? S_OK : E_FAIL;
}
