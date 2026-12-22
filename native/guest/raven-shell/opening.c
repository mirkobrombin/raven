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

/* The structure of the narrow call has the layout of the wide one; only its texts differ. */
BOOL WINAPI ShellExecuteExA(SHELLEXECUTEINFOA *request)
{
	BOOL (WINAPI *execute)(SHELLEXECUTEINFOW *) = raven_system_call("ShellExecuteExW");
	SHELLEXECUTEINFOW wide;
	WCHAR *texts[5];
	BOOL result;
	DWORD error;
	if (!execute || !request || request->cbSize != sizeof *request) {
		SetLastError(ERROR_ACCESS_DENIED);
		return FALSE;
	}
	CopyMemory(&wide, request, sizeof wide);
	wide.lpVerb = texts[0] = task_wide(request->lpVerb);
	wide.lpFile = texts[1] = task_wide(request->lpFile);
	wide.lpParameters = texts[2] = task_wide(request->lpParameters);
	wide.lpDirectory = texts[3] = task_wide(request->lpDirectory);
	wide.lpClass = texts[4] = (request->fMask & SEE_MASK_CLASSKEY) == SEE_MASK_CLASSNAME ? task_wide(request->lpClass) : NULL;
	result = execute(&wide);
	error = GetLastError();
	request->hInstApp = wide.hInstApp;
	request->hProcess = wide.hProcess;
	for (int index = 0; index < ARRAYSIZE(texts); ++index)
		HeapFree(GetProcessHeap(), 0, texts[index]);
	SetLastError(error);
	return result;
}

static HRESULT open_path(HWND window, const WCHAR *path)
{
	BOOL (WINAPI *execute)(SHELLEXECUTEINFOW *) = raven_system_call("ShellExecuteExW");
	SHELLEXECUTEINFOW request = {sizeof request};
	request.hwnd = window;
	request.lpFile = path;
	request.nShow = SW_SHOWNORMAL;
	return !execute ? E_FAIL : execute(&request) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

/* Opens a folder. Without items the list names the item to show, and its folder is opened. */
HRESULT WINAPI SHOpenFolderAndSelectItems(PCIDLIST_ABSOLUTE folder, UINT count, PCUITEMID_CHILD_ARRAY items, DWORD flags)
{
	WCHAR path[MAX_PATH];
	if (!folder || (count && !items) || !raven_list_path(L"", (PCUIDLIST_RELATIVE)folder, path, MAX_PATH))
		return E_INVALIDARG;
	if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	if (!count)
		parent_directory(path);
	return open_path(NULL, path);
}

HRESULT WINAPI SHOpenWithDialog(HWND window, const OPENASINFO *request)
{
	return request && request->pcszFile ? open_path(window, request->pcszFile) : E_INVALIDARG;
}

/* No window of a file manager holds the program, so there is none to keep alive. */
HRESULT WINAPI SHGetInstanceExplorer(IUnknown **out)
{
	*out = NULL;
	return E_FAIL;
}

void WINAPI SHSetInstanceExplorer(IUnknown *object) {}

/* Pictures --------------------------------------------------------------------------------------------------- */

UINT WINAPI ExtractIconExA(LPCSTR file, int index, HICON *large, HICON *small, UINT count)
{
	WCHAR path[MAX_PATH];
	return file && widen(file, path, MAX_PATH) ? shell_icons(path, index, large, small, count) : 0;
}

/* The lists of the system's pictures: the small one, and the large one for all the others. */
HRESULT WINAPI SHGetImageList(int kind, REFIID iid, void **out)
{
	HRESULT (WINAPI *query)(HIMAGELIST, REFIID, void **) = (void *)GetProcAddress(LoadLibraryW(L"comctl32.dll"), "HIMAGELIST_QueryInterface");
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (kind < 0 || kind > SHIL_LAST)
		return E_INVALIDARG;
	return query ? query(system_icons(kind == SHIL_SMALL || kind == SHIL_SYSSMALL), iid, out) : E_FAIL;
}

/* The recycle bin -------------------------------------------------------------------------------------------- */

static const WCHAR bin[] = L"C:\\$Recycle.Bin";

/* How many bytes the files below a folder have; deletes them on the way when asked to. */
static ULONGLONG walk_bin(const WCHAR *folder, BOOL delete, DWORD *items)
{
	WCHAR path[MAX_PATH];
	WIN32_FIND_DATAW found;
	ULONGLONG size = 0;
	HANDLE search;
	join_path(path, MAX_PATH, folder, L"*");
	search = FindFirstFileW(path, &found);
	if (search == INVALID_HANDLE_VALUE)
		return 0;
	do {
		const BOOL link = found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT, directory = found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
		if (!lstrcmpW(found.cFileName, L".") || !lstrcmpW(found.cFileName, L"..") || !lstrcmpiW(found.cFileName, L"desktop.ini"))
			continue;
		if (items)
			++*items;
		join_path(path, MAX_PATH, folder, found.cFileName);
		if (!directory)
			size += (ULONGLONG)found.nFileSizeHigh << 32 | found.nFileSizeLow;
		/* A link is taken away itself; what it leads to is not in the bin. */
		if (directory && !link)
			size += walk_bin(path, delete, NULL);
		if (delete && found.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
			SetFileAttributesW(path, found.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
		if (delete && !(directory ? RemoveDirectoryW(path) : DeleteFileW(path)))
			SetLastError(ERROR_ACCESS_DENIED);
	} while (FindNextFileW(search, &found));
	FindClose(search);
	return size;
}

/* The one bin is that of drive C:. */
static BOOL has_bin(const WCHAR *root) { return !root || !*root || (*root | 32) == L'c'; }

HRESULT WINAPI SHQueryRecycleBinW(LPCWSTR root, SHQUERYRBINFO *out)
{
	DWORD items = 0;
	if (!out || out->cbSize < sizeof *out)
		return E_INVALIDARG;
	out->i64Size = has_bin(root) ? walk_bin(bin, FALSE, &items) : 0;
	out->i64NumItems = items;
	return S_OK;
}

HRESULT WINAPI SHQueryRecycleBinA(LPCSTR root, SHQUERYRBINFO *out)
{
	const WCHAR wide[2] = {root ? *root : 0};
	return SHQueryRecycleBinW(wide, out);
}

HRESULT WINAPI SHEmptyRecycleBinW(HWND window, LPCWSTR root, DWORD flags)
{
	DWORD items = 0;
	if (has_bin(root))
		walk_bin(bin, FALSE, &items);
	if (!items)
		return E_UNEXPECTED;
	if (!(flags & SHERB_NOCONFIRMATION) &&
		MessageBoxW(window, L"Are you sure you want to permanently delete all the items in the Recycle Bin?", L"Empty Recycle Bin", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
		return HRESULT_FROM_WIN32(ERROR_CANCELLED);
	walk_bin(bin, TRUE, NULL);
	items = 0;
	walk_bin(bin, FALSE, &items);
	return items ? HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) : S_OK;
}

HRESULT WINAPI SHEmptyRecycleBinA(HWND window, LPCSTR root, DWORD flags)
{
	const WCHAR wide[2] = {root ? *root : 0};
	return SHEmptyRecycleBinW(window, wide, flags);
}

/* The file operations give no mappings of names, so there is never one to free. */
void WINAPI SHFreeNameMappings(HANDLE mappings) {}
