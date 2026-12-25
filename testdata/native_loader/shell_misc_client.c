/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Small calls of shell32.dll, some of which have only a number on Windows, against what Windows answers. */
#include <windows.h>
#include <shlobj.h>
#include "measured_lines.h"
#include "shell_misc_answers.inc"

static HMODULE shell;
static WCHAR folder[MAX_PATH];

static void *call(const char *name, int number)
{
	void *found = (void *)GetProcAddress(shell, name);
	if (!found && number)
		found = (void *)GetProcAddress(shell, MAKEINTRESOURCEA(number));
	if (!found)
		note("%s is missing\n", name);
	return found;
}

static void quotes(void)
{
	static const WCHAR *const texts[] = {L"plain", L"two words", L"a;b", L"a,b", L"a^b", L"say \"x\"", L"", L" ", L"a&b", L"(a)", L"a'b", L"a=b", L"a%b", L"tab\tbed"};
	DWORD (WINAPI *const wide)(LPWSTR, DWORD) = call("CheckEscapesW", 0);
	if (!wide)
		return;
	for (int index = 0; index < (int)ARRAYSIZE(texts); ++index) {
		WCHAR text[64];
		lstrcpyW(text, texts[index]);
		const DWORD answer = wide(text, 64);
		/* A text that stays as it is answers nothing of use. */
		note("escapes %d: %u [%S]\n", index, answer < 100 ? answer : 0, text);
	}
	for (DWORD room = 8; room < 14; ++room) {
		WCHAR text[64] = L"two words";
		const DWORD answer = wide(text, room);
		note("room %u: %u [%S]\n", room, answer, text);
	}
}

static void variables(void)
{
	DWORD (WINAPI *const wide)(LPWSTR, UINT) = call("DoEnvironmentSubstW", 0);
	DWORD (WINAPI *const narrow)(LPSTR, UINT) = call("DoEnvironmentSubstA", 0);
	static const UINT rooms[] = {64, 14, 13, 12, 11, 4};
	SetEnvironmentVariableW(L"RAVEN_WORD", L"longer");
	if (!wide || !narrow)
		return;
	for (int index = 0; index < (int)ARRAYSIZE(rooms); ++index) {
		WCHAR text[64] = L"a %RAVEN_WORD% b %no%";
		char bytes[64] = "a %RAVEN_WORD% b %no%";
		text[index ? 14 : 21] = 0;
		bytes[index ? 14 : 21] = 0;
		DWORD answer = wide(text, rooms[index]);
		note("subst %u: %x [%S]", rooms[index], answer, text);
		answer = narrow(bytes, rooms[index]);
		note(" %x [%s]\n", answer, bytes);
	}
}

static void names(void)
{
	static const WCHAR *const texts[] = {L"plain.txt", L"a\\b", L"a/b", L"a:b", L"a*b?c", L"<a>|\"b\"", L"tab\tbed", L"", L"dots...", L"trail ", L"a;b,c+d=[e]"};
	static const WCHAR *const files[] = {L"a.exe", L"a.EXE", L"a.com", L"a.bat", L"a.cmd", L"a.pif", L"a.scf", L"a.scr", L"a.lnk", L"a.msi", L"a.js", L"a.vbs", L"exe", L""};
	int (WINAPI *const cleaned)(LPCWSTR, LPWSTR) = call("PathCleanupSpec", 171);
	BOOL (WINAPI *const program)(LPCWSTR) = call("PathIsExe", 43);
	BOOL (WINAPI *const unique)(LPWSTR, LPCWSTR, LPCWSTR, LPCWSTR) = call("PathYetAnotherMakeUniqueName", 75);
	WCHAR text[600], made[MAX_PATH];
	for (int index = 0; cleaned && index < (int)ARRAYSIZE(texts); ++index) {
		lstrcpyW(text, texts[index]);
		int answer = cleaned(NULL, text);
		note("cleanup %d: %x [%S]", index, answer, text);
		lstrcpyW(text, texts[index]);
		answer = cleaned(L"C:\\", text);
		note(" in a folder %x [%S]\n", answer, text);
	}
	static const int lengths[] = {200, 250, 255, 258, 259, 260, 270};
	for (int index = 0; cleaned && index < (int)ARRAYSIZE(lengths); ++index)
		for (int in = 0; in < 2; ++in) {
			for (int at = 0; at < lengths[index]; ++at)
				text[at] = L'n';
			text[lengths[index]] = 0;
			const int answer = cleaned(in ? L"C:\\some" : NULL, text);
			note("long %d %d: %x %d\n", lengths[index], in, answer, lstrlenW(text));
		}
	for (int index = 0; program && index < (int)ARRAYSIZE(files); ++index)
		note("program %S: %d\n", files[index], program(files[index]) != 0);
	for (int index = 0; unique && index < 4; ++index) {
		*made = 0;
		const BOOL answer = unique(made, folder, L"SHORT.TXT", index == 3 ? NULL : L"A long name.txt");
		const WCHAR *last = made;
		for (const WCHAR *at = made; *at; ++at)
			if (*at == L'\\')
				last = at + 1;
		note("unique %d: %d [%S]\n", index, answer, last);
		if (index < 2)
			CloseHandle(CreateFileW(made, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE * 0, NULL));
	}
	lstrcpyW(made, folder);
	lstrcatW(made, L"\\A long name.txt");
	DeleteFileW(made);
	lstrcpyW(made, folder);
	lstrcatW(made, L"\\A long name (2).txt");
	DeleteFileW(made);
}

static void disks(void)
{
	int (WINAPI *const kind)(int, BOOL) = call("RealDriveType", 524);
	BOOL (WINAPI *const wide)(LPCWSTR) = call("IsLFNDriveW", 42);
	BOOL (WINAPI *const narrow)(LPCSTR) = call("IsLFNDriveA", 41);
	BOOL (WINAPI *const room)(LPCWSTR, ULARGE_INTEGER *, ULARGE_INTEGER *, ULARGE_INTEGER *) = call("SHGetDiskFreeSpaceExW", 0);
	ULARGE_INTEGER own = {0}, all = {0}, left = {0};
	if (!kind || !wide || !narrow || !room)
		return;
	note("drive c %d q %d\n", kind(2, FALSE), kind(16, FALSE));
	note("long names %d %d %d %d %d\n", wide(L"C:\\") != 0, wide(NULL) != 0, wide(L"C:\\Windows\\x") != 0, wide(L"Q:\\") != 0, narrow("C:\\") != 0);
	const BOOL answer = room(L"C:\\", &own, &all, &left);
	note("space %d %d\n", answer, own.QuadPart && all.QuadPart >= left.QuadPart && left.QuadPart >= own.QuadPart);
}

static void lists(void)
{
	PIDLIST_ABSOLUTE (WINAPI *const from)(PCSTR) = call("ILCreateFromPathA", 189);
	HRESULT (WINAPI *const save)(IStream *, PCUIDLIST_RELATIVE) = call("ILSaveToStream", 27);
	DWORD (WINAPI *const restricted)(UINT) = call("SHRestricted", 100);
	if (!from || !save || !restricted)
		return;
	PIDLIST_ABSOLUTE list = from("C:\\");
	IStream *stream = NULL;
	note("list %d nothing %d\n", list != NULL, from("C:\\no such folder\\file") != NULL);
	CreateStreamOnHGlobal(NULL, TRUE, &stream);
	const HRESULT result = save(stream, list);
	STATSTG state;
	stream->lpVtbl->Stat(stream, &state, STATFLAG_NONAME);
	HGLOBAL memory;
	GetHGlobalFromStream(stream, &memory);
	const WORD *words = GlobalLock(memory);
	note("saved %x whole %d counted %d\n", result, state.cbSize.LowPart == ILGetSize(list) + 2, words[0] == ILGetSize(list));
	stream->lpVtbl->Release(stream);
	ILFree(list);
	note("restricted %u %u\n", restricted(1), restricted(0x4000000a));
}

static LRESULT CALLBACK answer_box(int code, WPARAM wparam, LPARAM lparam)
{
	WCHAR kind[16], title[64];
	const HWND window = (HWND)wparam;
	if (code != HCBT_ACTIVATE || !GetClassNameW(window, kind, 16) || lstrcmpW(kind, L"#32770"))
		return CallNextHookEx(NULL, code, wparam, lparam);
	GetWindowTextW(window, title, 64);
	note("box [%S]", title);
	EndDialog(window, IDOK);
	return 0;
}

static void boxes(void)
{
	int (WINAPIV *const wide)(HINSTANCE, HWND, LPCWSTR, LPCWSTR, UINT, ...) = call("ShellMessageBoxW", 182);
	int (WINAPIV *const narrow)(HINSTANCE, HWND, LPCSTR, LPCSTR, UINT, ...) = call("ShellMessageBoxA", 183);
	const HWND owner = CreateWindowExW(0, L"STATIC", L"Owner", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, NULL, NULL);
	const HHOOK hook = SetWindowsHookExW(WH_CBT, answer_box, NULL, GetCurrentThreadId());
	if (!wide || !narrow)
		return;
	note(" answer %d\n", wide(NULL, NULL, L"%1 has %2!d! files", L"Title", MB_OK, L"The folder", 7));
	note(" answer %d\n", narrow(NULL, owner, "%1 has %2!d! files", "Title", MB_OK, "The folder", 7));
	note(" answer %d\n", wide(NULL, owner, L"plain", NULL, MB_OK));
	note(" answer %d\n", wide(NULL, NULL, L"plain", NULL, MB_OK));
	note(" answer %d\n", narrow(NULL, owner, "plain", NULL, MB_OK));
	note(" answer %d\n", wide(NULL, NULL, MAKEINTRESOURCEW(1), L"Title", MB_OK));
	UnhookWindowsHookEx(hook);
	DestroyWindow(owner);
}

static void show_icon(const char *what, HICON icon)
{
	ICONINFO info = {0};
	BITMAP image = {0};
	const BOOL real = (UINT_PTR)icon > 1 && GetIconInfo(icon, &info);
	if (real) {
		GetObjectW(info.hbmMask, sizeof image, &image);
		DeleteObject(info.hbmMask);
		if (info.hbmColor)
			DeleteObject(info.hbmColor);
	}
	note("%s %d", what, real ? (int)image.bmWidth : -(int)(UINT_PTR)icon);
	if (real)
		DestroyIcon(icon);
}

static void icons(void)
{
	HICON (WINAPI *const extract)(HINSTANCE, LPCSTR, UINT) = call("ExtractIconA", 0);
	HRESULT (WINAPI *const by_default)(LPCSTR, int, UINT, HICON *, HICON *, UINT) = call("SHDefExtractIconA", 0);
	UINT (WINAPI *const several)(LPCWSTR, int, int, int, HICON *, UINT *, UINT, UINT) = call("SHExtractIconsW", 0);
	HICON (WINAPI *const copied)(HINSTANCE, HICON) = call("DuplicateIcon", 0);
	HICON (WINAPI *const associated)(HINSTANCE, LPWSTR, WORD *) = call("ExtractAssociatedIconW", 0);
	WCHAR file[MAX_PATH];
	HICON large = NULL, small = NULL, got[2] = {NULL};
	UINT ids[2] = {0};
	WORD index = 0;
	if (!extract || !by_default || !several || !copied || !associated)
		return;
	note("text file %d missing %d\n", -(int)(UINT_PTR)extract(NULL, "C:\\Windows\\win.ini", 0), -(int)(UINT_PTR)extract(NULL, "C:\\no such file", 0));
	show_icon("first", extract(NULL, "shell32.dll", 0));
	note(" some %d\n", (int)(UINT_PTR)extract(NULL, "shell32.dll", (UINT)-1) > 1);
	const HRESULT result = by_default("shell32.dll", 0, 0, &large, &small, MAKELONG(48, 24));
	note("default %x", result);
	show_icon(" large", large);
	show_icon(" small", small);
	note(" missing %x\n", by_default("C:\\no such file", 0, 0, &large, &small, MAKELONG(48, 24)));
	const UINT count = several(L"shell32.dll", 0, 32, 32, got, ids, 1, 0);
	note("several %u", count);
	show_icon(" one", got[0]);
	note("\n");
	show_icon("copy", copied(NULL, LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION)));
	note("\n");
	GetModuleFileNameW(NULL, file, MAX_PATH);
	index = 0;
	const HICON own = associated(NULL, file, &index);
	show_icon("own", own);
	note(" index %d\n", index);
	lstrcpyW(file, L"C:\\no such file.zzz");
	index = 0;
	const HICON none = associated(NULL, file, &index);
	show_icon("missing", none);
	note(" index %d [%S]\n", index, file);
}

/* ---- the older names ---- */

static void older_names(void)
{
	int (WINAPI *const network)(int) = call("IsNetDrive", 66);
	HRESULT (WINAPI *const formats)(UINT, const FORMATETC *, IEnumFORMATETC **) = call("SHCreateStdEnumFmtEtc", 74);
	HRESULT (WINAPI *const make)(LPCWSTR, const CLSID *, IUnknown *, REFIID, void **) = call("SHCoCreateInstance", 102);
	HRESULT (WINAPI *const known)(REFKNOWNFOLDERID, DWORD, HANDLE, LPWSTR, UINT) = call("SHGetFolderPathEx", 0);
	BOOL (WINAPI *const removed)(LPCWSTR) = call("Win32DeleteFile", 164);
	WCHAR text[MAX_PATH] = L"";
	if (network)
		note("network c %d q %d\n", network(2), network(16));
	if (formats) {
		const FORMATETC two[2] = {{CF_TEXT, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}, {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
		IEnumFORMATETC *list = NULL;
		FORMATETC got[4];
		ULONG count = 0;
		HRESULT result = formats(2, two, &list);
		note("formats %x", result);
		result = list->lpVtbl->Next(list, 4, got, &count);
		note(" next %x %u %d\n", result, count, count == 2 ? got[1].cfFormat : -1);
		list->lpVtbl->Release(list);
	}
	if (make) {
		IUnknown *link = NULL;
		HRESULT result = make(L"{00021401-0000-0000-C000-000000000046}", NULL, NULL, &IID_IUnknown, (void **)&link);
		note("object %x %d", result, link != NULL);
		if (link)
			link->lpVtbl->Release(link);
		result = make(NULL, &CLSID_ShellLink, NULL, &IID_IUnknown, (void **)&link);
		note(" %x", result);
		if (link)
			link->lpVtbl->Release(link);
		note(" %x\n", make(L"nothing", NULL, NULL, &IID_IUnknown, (void **)&link));
	}
	if (known) {
		HRESULT result = known(&FOLDERID_Windows, 0, NULL, text, MAX_PATH);
		note("folder %x [%S]", result, text);
		result = known(&FOLDERID_Windows, 0, NULL, text, 4);
		note(" small %x [%S]\n", result, text);
	}
	if (removed) {
		lstrcpyW(text, folder);
		lstrcatW(text, L"\\raven delete.txt");
		CloseHandle(CreateFileW(text, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
		note("deleted %d", removed(text));
		note(" again %d\n", removed(text));
	}
}

#ifndef SHOW_LINES
/* Names newer versions of Windows have no more, and old programs still ask for. */
static BOOL gone_names(void)
{
	LONG (WINAPI *const open_key)(HKEY, LPCWSTR, HKEY *) = (void *)GetProcAddress(shell, "SHRegOpenKeyW");
	LONG (WINAPI *const value)(HKEY, LPCWSTR, DWORD *, DWORD *, BYTE *, DWORD *) = (void *)GetProcAddress(shell, "SHRegQueryValueExW");
	LONG (WINAPI *const close_key)(HKEY) = (void *)GetProcAddress(shell, "SHRegCloseKey");
	DWORD (WINAPI *const change)(LPWSTR) = (void *)GetProcAddress(shell, "SheChangeDirW");
	DWORD (WINAPI *const folder_of)(DWORD, LPWSTR) = (void *)GetProcAddress(shell, "SheGetDirW");
	WCHAR text[MAX_PATH] = L"", before[MAX_PATH];
	DWORD size = sizeof text;
	HKEY key = NULL;
	if (!open_key || !value || !close_key || !change || !folder_of)
		return FALSE;
	if (open_key(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows NT\\CurrentVersion", &key) || value(key, L"SystemRoot", NULL, NULL, (BYTE *)text, &size) || !*text || close_key(key))
		return FALSE;
	GetCurrentDirectoryW(MAX_PATH, before);
	const BOOL moved = !change((WCHAR *)L"C:\\Windows") && change((WCHAR *)L"C:\\no such folder") && !folder_of(0, text) && !lstrcmpiW(text, L"C:\\Windows") &&
		!folder_of(3, text) && !lstrcmpiW(text, L"C:\\Windows");
	SetCurrentDirectoryW(before);
	return moved;
}
#endif

/* ---- changes ---- */

enum { CHANGED = WM_USER + 5 };
static int seen;
static BOOL types_changed;

static LRESULT CALLBACK watcher(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	PIDLIST_ABSOLUTE *lists = (PIDLIST_ABSOLUTE *)wparam;
	LONG event = (LONG)lparam;
	HANDLE lock = NULL;
	WCHAR path[2][MAX_PATH] = {L"", L""};
	if (message != CHANGED && message != CHANGED + 1)
		return DefWindowProcW(window, message, wparam, lparam);
	if (message == CHANGED + 1 && !(lock = SHChangeNotification_Lock((HANDLE)wparam, (DWORD)lparam, &lists, &event)))
		return 0;
	/* Other programs say this one, too. */
	if (event == SHCNE_ASSOCCHANGED) {
		types_changed = TRUE;
		SHChangeNotification_Unlock(lock);
		return 0;
	}
	++seen;
	for (int index = 0; index < 2; ++index) {
		if (!lists[index] || !SHGetPathFromIDListW(lists[index], path[index]))
			continue;
		const WCHAR *last = path[index];
		for (const WCHAR *at = last; *at; ++at)
			if (*at == L'\\' && at[1])
				last = at + 1;
		MoveMemory(path[index], last, (lstrlenW(last) + 1) * sizeof(WCHAR));
	}
	note("  %s %x [%S] [%S] %d %d\n", lock ? "new" : "old", event, path[0], path[1], lists[0] != NULL, lists[1] != NULL);
	if (lock)
		SHChangeNotification_Unlock(lock);
	return 0;
}

static void told(const char *what, LONG event, UINT flags, const void *first, const void *second)
{
	MSG message;
	const int before = seen;
	const DWORD start = GetTickCount();
	note("%s\n", what);
	SHChangeNotify(event, flags, first, second);
	while (GetTickCount() - start < 700) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		Sleep(10);
	}
	note("  %d\n", seen - before);
}

static void changes(void)
{
	const WNDCLASSW class = {.lpfnWndProc = watcher, .lpszClassName = L"Watcher", .hInstance = GetModuleHandleW(NULL)};
	WCHAR base[MAX_PATH], file[MAX_PATH], deep[MAX_PATH], other[MAX_PATH];
	char narrow[MAX_PATH];
	SHChangeNotifyEntry entries[2] = {{NULL, FALSE}, {NULL, TRUE}};
	RegisterClassW(&class);
	const HWND window = CreateWindowExW(0, L"Watcher", NULL, 0, 0, 0, 0, 0, NULL, NULL, class.hInstance, NULL);
	lstrcpyW(base, folder);
	lstrcatW(base, L"raven changes");
	CreateDirectoryW(base, NULL);
	wsprintfW(file, L"%s\\a.txt", base);
	wsprintfW(other, L"%s\\b.txt", base);
	wsprintfW(deep, L"%s\\in", base);
	CreateDirectoryW(deep, NULL);
	lstrcatW(deep, L"\\c.txt");
	WideCharToMultiByte(CP_ACP, 0, file, -1, narrow, MAX_PATH, NULL, NULL);
	entries[0].pidl = ILCreateFromPathW(base);
	ULONG id = SHChangeNotifyRegister(window, SHCNRF_ShellLevel | SHCNRF_NewDelivery, SHCNE_ALLEVENTS, CHANGED + 1, 1, entries);
	note("registered %d\n", id != 0);
	told("created", SHCNE_CREATE, SHCNF_PATHW, file, NULL);
	told("created narrow", SHCNE_CREATE, SHCNF_PATHA, narrow, NULL);
	told("renamed", SHCNE_RENAMEITEM, SHCNF_PATHW, file, other);
	told("deep", SHCNE_CREATE, SHCNF_PATHW, deep, NULL);
	told("itself", SHCNE_UPDATEDIR, SHCNF_PATHW, base, NULL);
	told("elsewhere", SHCNE_CREATE, SHCNF_PATHW, L"C:\\Windows\\elsewhere.txt", NULL);
	types_changed = FALSE;
	told("programs", SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
	note("  types %d\n", types_changed);
	told("list", SHCNE_ATTRIBUTES, SHCNF_IDLIST, entries[0].pidl, NULL);
	told("flush", SHCNE_DELETE, SHCNF_PATHW | SHCNF_FLUSH, file, NULL);
	note("left %d %d\n", SHChangeNotifyDeregister(id) != 0, SHChangeNotifyDeregister(id) != 0);
	told("nobody", SHCNE_CREATE, SHCNF_PATHW, file, NULL);
	entries[1].pidl = entries[0].pidl;
	id = SHChangeNotifyRegister(window, SHCNRF_ShellLevel, SHCNE_CREATE | SHCNE_DELETE, CHANGED, 1, entries + 1);
	note("registered %d\n", id != 0);
	told("created", SHCNE_CREATE, SHCNF_PATHW, file, NULL);
	told("deep", SHCNE_DELETE, SHCNF_PATHW, deep, NULL);
	told("not asked", SHCNE_MKDIR, SHCNF_PATHW, file, NULL);
	SHChangeNotifyDeregister(id);
	id = SHChangeNotifyRegister(window, SHCNRF_InterruptLevel | SHCNRF_NewDelivery, SHCNE_ALLEVENTS, CHANGED + 1, 1, entries);
	note("registered for the disk %d\n", id != 0);
	told("shell level", SHCNE_CREATE, SHCNF_PATHW, file, NULL);
	SHChangeNotifyDeregister(id);
	note("nothing %d %d\n", SHChangeNotifyRegister(window, SHCNRF_ShellLevel, SHCNE_ALLEVENTS, CHANGED, 0, entries) != 0,
		SHChangeNotifyRegister(NULL, SHCNRF_ShellLevel, SHCNE_ALLEVENTS, CHANGED, 1, entries) != 0);
	DestroyWindow(window);
	ILFree((PIDLIST_ABSOLUTE)entries[0].pidl);
	wsprintfW(deep, L"%s\\in", base);
	RemoveDirectoryW(deep);
	RemoveDirectoryW(base);
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	shell = LoadLibraryW(L"shell32.dll");
	GetTempPathW(MAX_PATH, folder);
	GetLongPathNameW(folder, folder, MAX_PATH);
	quotes();
	variables();
	names();
	disks();
	lists();
	boxes();
	icons();
	older_names();
	changes();
#ifndef SHOW_LINES
	if (!gone_names())
		note("the old names are not right\n");
#endif
	measured_end();
	return measured_bad ? 1 : 0;
}
