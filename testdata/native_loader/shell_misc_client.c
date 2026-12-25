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
