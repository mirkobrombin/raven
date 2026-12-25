/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* shlwapi's less common functions: settings of the user before those of the machine, threads that hold an object, memory shared by handle,
 * comparisons by code, addresses, hashes and sizes as text. The status is the line that failed. */
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <shlwapi.h>
#include <intshcut.h>

DWORD WINAPI SHDeleteOrphanKeyA(HKEY parent, LPCSTR name);

#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

void *memset(void *to, int value, size_t count)
{
	for (volatile unsigned char *at = to; count--; ++at)
		*at = (unsigned char)value;
	return to;
}

static BOOL same(const char *a, const char *b) { return !lstrcmpA(a, b); }

static void text(void)
{
	char out[64];
	WCHAR wide[64];
	BYTE hash[8];
	CHECK(StrCmpCA("a", "B") > 0 && StrCmpICA("a", "B") < 0 && !StrCmpNCA("abc", "abd", 2) && !StrCmpICW(L"Ab", L"aB"));
	CHECK(!ChrCmpIA('a', 'A') && ChrCmpIA('a', 'b') && IsCharSpaceW(' ') && !IsCharSpaceA('x'));
	lstrcpyA(out, "ab");
	CHECK(same(StrCatBuffA(out, "cdef", 5), "abcd") && StrChrIA(out, 'C') == out + 2 && !StrChrNW(L"abc", 'c', 2));
	CHECK(StrStrNIW(L"xxABy", L"ab", 4) && !StrStrNIW(L"xxABy", L"ab", 3) && !StrStrNW(L"xxABy", L"ab", 5));
	CHECK(SHAnsiToUnicode("four", wide, 3) == 3 && !lstrcmpW(wide, L"fo") && SHUnicodeToAnsi(L"four", out, 64) == 5 && same(out, "four"));
	lstrcpyA(out, "Save &As &&");
	CHECK(SHStripMneumonicA(out) == 'A' && same(out, "Save As &"));
	CHECK(StrFromTimeIntervalA(out, 64, 3661000, 6) && same(out, " 1 hr 1 min 1 sec"));
	CHECK(same(StrFormatByteSizeA(532, out, 64), "532 bytes") && same(StrFormatByteSizeA(1500000, out, 64), "1.43 MB"));
	CHECK(StrFormatByteSizeEx(1023 * 1024 + 1000, SFBS_FLAGS_TRUNCATE_UNDISPLAYED_DECIMAL_DIGITS, wide, 64) == S_OK && !lstrcmpW(wide, L"0.99 MB"));
	CHECK(HashData((BYTE *)"", 0, hash, sizeof hash) == S_OK && hash[0] == 0 && hash[7] == 7);
	CHECK(HashData((BYTE *)"\0", 1, hash, sizeof hash) == S_OK && hash[0] == 1 && hash[1] == 14 && hash[2] == 110);
}

static void addresses(void)
{
	PARSEDURLA parts = {sizeof parts};
	char out[MAX_PATH];
	WCHAR *path;
	DWORD room = MAX_PATH;
	CHECK(ParseURLA("url:HTTP://host/x", &parts) == S_OK && parts.nScheme == URL_SCHEME_HTTP && parts.cchProtocol == 4 && same(parts.pszSuffix, "//host/x"));
	CHECK(ParseURLA("c:\\x", &parts) == URL_E_INVALID_SYNTAX);
	CHECK(same(UrlGetLocationA("http://host/x#part"), "#part") && !UrlGetLocationA("file:///c:/x#part"));
	CHECK(!UrlCompareA("http://host/x/", "http://host/x", TRUE) && UrlCompareA("http://host/x/", "http://host/x", FALSE));
	CHECK(PathCreateFromUrlAlloc(L"file:///c:/one%20two", &path, 0) == S_OK && !lstrcmpW(path, L"c:\\one two"));
	HeapFree(GetProcessHeap(), 0, path);
	CHECK(PathCreateFromUrlA("file://c:/one%20two%2f", out, &room, 0) == S_OK && same(out, "c:\\one%20two%2f"));
	room = MAX_PATH;
	CHECK(PathCreateFromUrlA("file:///server/one%2ftwo", out, &room, 0) == S_OK && same(out, "\\server\\one/two"));
	room = MAX_PATH;
	CHECK(PathCreateFromUrlA("file://LocalHost/c|/x", out, &room, 0) == S_OK && same(out, "c:\\x"));
}

static void paths(void)
{
	const char *const suffixes[] = {".txt", ".tar.gz"};
	char file[MAX_PATH] = "scrrun.dll", blanks[] = "  a b  ";
	const char *none[] = {NULL};
	CHECK(same(PathFindNextComponentA("c:\\one\\two"), "one\\two") && PathIsSameRootA("c:\\one", "c:\\two") && !PathIsSameRootA("c:\\one", "d:\\one"));
	CHECK(same(PathFindSuffixArrayA("x.tar.gz", suffixes, 2), ".tar.gz") && !PathFindSuffixArrayA("x.TXT", suffixes, 2));
	CHECK(PathFindOnPathA(file, none) && lstrlenA(file) > 10 && PathFileExistsA(file));
	PathRemoveBlanksA(blanks);
	CHECK(same(blanks, "a b") && PathMatchSpecExW(L"one.doc", L"*.txt; *.doc", PMSF_MULTIPLE) == S_OK);
	CHECK(PathMatchSpecExW(L"one.doc", L"*.txt;*.doc", PMSF_NORMAL) == S_FALSE);
	lstrcpyA(file, "c:\\one.txt");
	CHECK(PathRenameExtensionA(file, ".doc") && same(file, "c:\\one.doc") && same(PathBuildRootA(file, 3), "D:\\"));
}
