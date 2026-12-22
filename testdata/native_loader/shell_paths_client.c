/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The calls of shlwapi on the registry, on paths and on strings that programs use less. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>

static const WCHAR base[] = L"Software\\RavenShellPaths";
static WCHAR text[MAX_PATH];

static int settings(void)
{
	DWORD type = 0, size = sizeof text, number = 7, other = 0, keys = 0, values = 0;
	HKEY key;
	if (SHSetValueW(HKEY_CURRENT_USER, base, L"Name", REG_SZ, L"value", 12) || SHSetValueW(HKEY_CURRENT_USER, base, L"Number", REG_DWORD, &number, 4))
		return 10;
	if (SHGetValueW(HKEY_CURRENT_USER, base, L"Name", &type, text, &size) || type != REG_SZ || size != 12 || lstrcmpW(text, L"value"))
		return 11;
	size = 4;
	if (SHGetValueA(HKEY_CURRENT_USER, "Software\\RavenShellPaths", "Number", &type, &other, &size) || type != REG_DWORD || other != 7)
		return 12;
	size = sizeof text;
	if (SHRegGetUSValueW(base, L"Name", &type, text, &size, FALSE, NULL, 0) || lstrcmpW(text, L"value"))
		return 13;
	size = sizeof text;
	if (SHRegGetUSValueW(base, L"Missing", &type, text, &size, FALSE, (void *)L"other", 12) || lstrcmpW(text, L"other") || !SHRegGetBoolUSValueW(base, L"Missing", FALSE, TRUE))
		return 14;
	if (RegOpenKeyW(HKEY_CURRENT_USER, base, &key) || SHQueryInfoKeyW(key, &keys, NULL, &values, NULL) || keys || values != 2 || RegCloseKey(key))
		return 15;
	if (SHDeleteValueW(HKEY_CURRENT_USER, base, L"Name") || !SHGetValueW(HKEY_CURRENT_USER, base, L"Name", NULL, NULL, NULL))
		return 16;
	return SHDeleteKeyW(HKEY_CURRENT_USER, base) || !SHGetValueW(HKEY_CURRENT_USER, base, L"Number", NULL, NULL, NULL) ? 17 : 0;
}

static int paths(void)
{
	WCHAR windows[MAX_PATH];
	lstrcpyW(text, L"C:\\folder.d\\file.txt");
	if (!PathRenameExtensionW(text, L".bak") || lstrcmpW(text, L"C:\\folder.d\\file.bak"))
		return 20;
	if (lstrcmpW(PathBuildRootW(text, 3), L"D:\\"))
		return 21;
	if (!PathIsUNCServerW(L"\\\\server") || PathIsUNCServerW(L"\\\\server\\share") || !PathIsUNCServerShareW(L"\\\\server\\share") || PathIsUNCServerShareW(L"\\\\server\\share\\more") || PathIsUNCServerW(L"C:\\"))
		return 22;
	lstrcpyW(text, L"C:\\setup[1].exe");
	PathUndecorateW(text);
	if (lstrcmpW(text, L"C:\\setup.exe"))
		return 23;
	lstrcpyW(text, L"C:\\program.exe,-12");
	if (PathParseIconLocationW(text) != -12 || lstrcmpW(text, L"C:\\program.exe"))
		return 24;
	GetWindowsDirectoryW(windows, MAX_PATH);
	lstrcatW(windows, L"\\Fonts");
	if (!PathUnExpandEnvStringsW(windows, text, MAX_PATH) || lstrcmpiW(text, L"%SystemRoot%\\Fonts") || PathUnExpandEnvStringsW(L"Q:\\nowhere", text, MAX_PATH))
		return 25;
	return PathGetCharTypeW(L'*') == GCT_WILD && PathGetCharTypeW(L'\\') == GCT_SEPARATOR && (PathGetCharTypeW(L'a') & GCT_SHORTCHAR) && PathGetCharTypeW(L'|') == GCT_INVALID ? 0 : 26;
}

static int fitting(void)
{
	HDC dc = CreateCompatibleDC(NULL);
	SIZE size;
	int before;
	lstrcpyW(text, L"C:\\a folder with a long name\\another folder\\file.txt");
	before = lstrlenW(text);
	GetTextExtentPoint32W(dc, text, before, &size);
	if (!PathCompactPathW(dc, text, size.cx) || lstrlenW(text) != before)
		return 30;
	if (!PathCompactPathW(dc, text, size.cx * 2 / 3) || lstrlenW(text) >= before || !StrStrW(text, L"...\\file.txt"))
		return 31;
	GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
	DeleteDC(dc);
	return size.cx > 0 ? 0 : 32;
}

static int strings(void)
{
	STRRET returned;
	WCHAR *copy = NULL;
	if (StrSpnW(L"aabbcd", L"ab") != 4 || StrCSpnW(L"aabbcd", L"dc") != 4 || StrSpnA("xyz", "a"))
		return 40;
	if (!StrFormatKBSizeW(1234567890123LL, text, MAX_PATH) || lstrcmpW(text, L"1,205,632,706 KB"))
		return 41;
	if (!StrFormatByteSizeW(5LL << 32, text, MAX_PATH) || lstrcmpW(text, L"20.0 GB"))
		return 42;
	if (!StrIsIntlEqualW(FALSE, L"NAMEs", L"name", 4) || StrIsIntlEqualW(TRUE, L"NAME", L"name", 4))
		return 43;
	returned.uType = STRRET_CSTR;
	lstrcpyA(returned.cStr, "an item");
	if (StrRetToStrW(&returned, NULL, &copy) || lstrcmpW(copy, L"an item"))
		return 44;
	CoTaskMemFree(copy);
	return StrRetToBufW(&returned, NULL, text, MAX_PATH) || lstrcmpW(text, L"an item") ? 45 : 0;
}

int raven_entry(void)
{
	int failed;
	(void)((failed = settings()) || (failed = paths()) || (failed = fitting()) || (failed = strings()));
	return failed;
}
