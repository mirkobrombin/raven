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

static void settings(void)
{
	static const char place[] = "Software\\Raven\\Rest";
	HUSKEY key;
	HKEY user;
	char value[16];
	DWORD size = sizeof value, type, count = 0;
	CHECK(!SHRegCreateUSKeyA(place, KEY_ALL_ACCESS, NULL, &key, SHREGSET_FORCE_HKCU | SHREGSET_FORCE_HKLM) && key);
	CHECK(!SHRegWriteUSValueA(key, "Both", REG_SZ, "machine", 8, SHREGSET_FORCE_HKLM));
	CHECK(!SHRegQueryUSValueA(key, "Both", &type, value, &size, FALSE, NULL, 0) && same(value, "machine"));
	CHECK(!SHRegWriteUSValueA(key, "Both", REG_SZ, "user", 5, SHREGSET_HKCU));
	size = sizeof value;
	CHECK(!SHRegQueryUSValueA(key, "Both", &type, value, &size, FALSE, NULL, 0) && same(value, "user") && type == REG_SZ && size == 5);
	size = sizeof value;
	CHECK(!SHRegQueryUSValueA(key, "Both", &type, value, &size, TRUE, NULL, 0) && same(value, "machine"));
	size = sizeof value;
	CHECK(!SHRegQueryUSValueA(key, "None", &type, value, &size, FALSE, "usual", 6) && same(value, "usual"));
	CHECK(!SHRegQueryInfoUSKeyA(key, NULL, NULL, &count, NULL, SHREGENUM_DEFAULT) && count == 1);
	CHECK(!SHRegDeleteUSValueA(key, "Both", SHREGDEL_HKCU));
	size = sizeof value;
	CHECK(!SHRegQueryUSValueA(key, "Both", &type, value, &size, FALSE, NULL, 0) && same(value, "machine"));
	CHECK(!SHRegCloseUSKey(key));
	CHECK(!RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Raven", 0, KEY_ALL_ACCESS, &user) && !SHDeleteOrphanKeyA(user, "Rest"));
	CHECK(RegOpenKeyExA(user, "Rest", 0, KEY_READ, &user) == ERROR_FILE_NOT_FOUND);
	CHECK(!SHDeleteKeyA(HKEY_LOCAL_MACHINE, place));
}

static DWORD first_thread, second_thread;
static IUnknown *seen;
static DWORD WINAPI before(void *data) { first_thread = *(DWORD *)data; return 0; }
static DWORD WINAPI after(void *data) { second_thread = GetCurrentThreadId(); SHGetThreadRef(&seen); return 7; }

static void threads(void)
{
	LONG count = 0;
	IUnknown *object, *again, *held = NULL;
	DWORD number = 5, code;
	HANDLE thread;
	CHECK(SHGetThreadRef(&again) == E_NOINTERFACE && SHCreateThreadRef(&count, &object) == S_OK && count == 1);
	CHECK(SHSetThreadRef(object) == S_OK && SHGetThreadRef(&again) == S_OK && again == object && count == 2 && IUnknown_Release(again) == 1);
	CHECK(SHCreateThreadWithHandle(after, &number, CTF_THREAD_REF | CTF_COINIT, before, &thread) && first_thread == 5);
	CHECK(!WaitForSingleObject(thread, 10000) && GetExitCodeThread(thread, &code) && code == 7 && second_thread != GetCurrentThreadId());
	CloseHandle(thread);
	CHECK(!seen && count == 1);
	SHSetThreadRef(NULL);
	IUnknown_Set(&held, object);
	CHECK(held == object && count == 2 && IUnknown_Release(object) == 1);
	IUnknown_AtomicRelease((void **)&held);
	CHECK(!held && !count);
}

static void shared(void)
{
	const HANDLE handle = SHAllocShared("shared", 7, GetCurrentProcessId());
	char *data = SHLockShared(handle, GetCurrentProcessId());
	CHECK(handle && data && same(data, "shared"));
	data[0] = 'S';
	CHECK(SHUnlockShared(data) && (data = SHLockShared(handle, GetCurrentProcessId())) && same(data, "Shared"));
	CHECK(SHUnlockShared(data) && SHFreeShared(handle, GetCurrentProcessId()));
}

void raven_entry(void)
{
	text();
	addresses();
	paths();
	settings();
	threads();
	shared();
	ExitProcess(0);
}
