/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: shlwapi's functions about paths and addresses that need no more than their text. */
#include "items.h"
#include <intshcut.h>
#include <wininet.h>

#define TEXT_ROOM INTERNET_MAX_URL_LENGTH

/* ---- addresses ---- */

static const struct { const char *name; UINT kind; } schemes[] = {
	{"ftp", URL_SCHEME_FTP}, {"http", URL_SCHEME_HTTP}, {"gopher", URL_SCHEME_GOPHER}, {"mailto", URL_SCHEME_MAILTO}, {"news", URL_SCHEME_NEWS},
	{"nntp", URL_SCHEME_NNTP}, {"telnet", URL_SCHEME_TELNET}, {"wais", URL_SCHEME_WAIS}, {"file", URL_SCHEME_FILE}, {"mk", URL_SCHEME_MK},
	{"https", URL_SCHEME_HTTPS}, {"shell", URL_SCHEME_SHELL}, {"snews", URL_SCHEME_SNEWS}, {"local", URL_SCHEME_LOCAL},
	{"javascript", URL_SCHEME_JAVASCRIPT}, {"vbscript", URL_SCHEME_VBSCRIPT}, {"about", URL_SCHEME_ABOUT}, {"res", URL_SCHEME_RES},
	{"ms-shell-rooted", URL_SCHEME_MSSHELLROOTED}, {"ms-shell-idlist", URL_SCHEME_MSSHELLIDLIST}, {"hcp", URL_SCHEME_MSHELP},
};

/* The kind of a scheme's name, which may be in either case. */
static UINT scheme_kind(const WCHAR *name, UINT length)
{
	for (int at = 0; at < ARRAYSIZE(schemes); ++at) {
		UINT same = 0;
		while (same < length && schemes[at].name[same] && (name[same] | (name[same] < 0x80 ? 0x20 : 0)) == schemes[at].name[same])
			++same;
		if (same == length && !schemes[at].name[same])
			return schemes[at].kind;
	}
	return URL_SCHEME_UNKNOWN;
}

static BOOL scheme_letter(WCHAR letter)
{
	return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || letter == '-' || letter == '+' || letter == '.';
}

/* Where the scheme starts and how long it is; a single letter is a drive. */
static BOOL find_scheme(const WCHAR *address, UINT *start, UINT *length)
{
	UINT from = 0, count = 0;
	if (!StrCmpNIW(address, L"url:", 4))
		from = 4;
	while (scheme_letter(address[from + count]))
		++count;
	*start = from;
	*length = count;
	return address[from + count] == ':' && count > 1;
}

HRESULT WINAPI ParseURLW(LPCWSTR address, PARSEDURLW *parts)
{
	UINT start, length;
	if (parts->cbSize != sizeof *parts)
		return E_INVALIDARG;
	if (!find_scheme(address, &start, &length))
		return URL_E_INVALID_SYNTAX;
	parts->pszProtocol = address + start;
	parts->cchProtocol = length;
	parts->pszSuffix = address + start + length + 1;
	parts->cchSuffix = lstrlenW(parts->pszSuffix);
	parts->nScheme = scheme_kind(address + start, length);
	return S_OK;
}

HRESULT WINAPI ParseURLA(LPCSTR address, PARSEDURLA *parts)
{
	WCHAR text[64];
	UINT start, length;
	int at = 0;
	if (parts->cbSize != sizeof *parts)
		return E_INVALIDARG;
	/* What comes before the first colon after the prefix is all that matters, and only plain letters count there. */
	for (; at < ARRAYSIZE(text) - 1 && address[at]; ++at)
		text[at] = (BYTE)address[at];
	text[at] = 0;
	if (!find_scheme(text, &start, &length))
		return URL_E_INVALID_SYNTAX;
	parts->pszProtocol = address + start;
	parts->cchProtocol = length;
	parts->pszSuffix = address + start + length + 1;
	parts->cchSuffix = lstrlenA(parts->pszSuffix);
	parts->nScheme = scheme_kind(text + start, length);
	return S_OK;
}

/* The place an address points to in its document, which a file's address has not. */
LPCWSTR WINAPI UrlGetLocationW(LPCWSTR address)
{
	PARSEDURLW parts = {sizeof parts};
	if (ParseURLW(address, &parts) != S_OK || parts.nScheme == URL_SCHEME_FILE)
		return NULL;
	for (const WCHAR *at = parts.pszSuffix; *at; ++at)
		if (*at == '#')
			return at;
	return NULL;
}

LPCSTR WINAPI UrlGetLocationA(LPCSTR address)
{
	PARSEDURLA parts = {sizeof parts};
	if (ParseURLA(address, &parts) != S_OK || parts.nScheme == URL_SCHEME_FILE)
		return NULL;
	for (const char *at = parts.pszSuffix; *at; ++at)
		if (*at == '#')
			return at;
	return NULL;
}

int WINAPI UrlCompareW(LPCWSTR one, LPCWSTR other, BOOL ignore_slash)
{
	int length = lstrlenW(one), other_length = lstrlenW(other), result;
	if (!ignore_slash)
		return StrCmpCW(one, other);
	if (length && one[length - 1] == '/')
		--length;
	if (other_length && other[other_length - 1] == '/')
		--other_length;
	result = StrCmpNCW(one, other, min(length, other_length));
	return result ? result : length - other_length;
}

int WINAPI UrlCompareA(LPCSTR one, LPCSTR other, BOOL ignore_slash)
{
	int length = lstrlenA(one), other_length = lstrlenA(other), result;
	if (!ignore_slash)
		return StrCmpCA(one, other);
	if (length && one[length - 1] == '/')
		--length;
	if (other_length && other[other_length - 1] == '/')
		--other_length;
	result = StrCmpNCA(one, other, min(length, other_length));
	return result ? result : length - other_length;
}

BOOL WINAPI UrlIsNoHistoryA(LPCSTR address) { return UrlIsA(address, URLIS_NOHISTORY); }
BOOL WINAPI UrlIsNoHistoryW(LPCWSTR address) { return UrlIsW(address, URLIS_NOHISTORY); }
BOOL WINAPI UrlIsOpaqueA(LPCSTR address) { return UrlIsA(address, URLIS_OPAQUE); }
BOOL WINAPI UrlIsOpaqueW(LPCWSTR address) { return UrlIsW(address, URLIS_OPAQUE); }

HRESULT WINAPI PathCreateFromUrlAlloc(PCWSTR address, PWSTR *path, DWORD flags)
{
	DWORD room = INTERNET_MAX_PATH_LENGTH;
	*path = HeapAlloc(GetProcessHeap(), 0, room * sizeof **path);
	if (!*path)
		return E_OUTOFMEMORY;
	const HRESULT status = PathCreateFromUrlW(address, *path, &room, flags);
	if (status != S_OK) {
		HeapFree(GetProcessHeap(), 0, *path);
		*path = NULL;
	}
	return status;
}

/* ---- parts of paths ---- */

LPWSTR WINAPI PathFindNextComponentW(LPCWSTR path)
{
	if (!path || !*path)
		return NULL;
	while (*path && *path != '\\')
		++path;
	if (*path && *++path == '\\')
		++path;
	return (LPWSTR)path;
}

LPSTR WINAPI PathFindNextComponentA(LPCSTR path)
{
	if (!path || !*path)
		return NULL;
	while (*path && *path != '\\')
		path = CharNextA(path);
	if (*path && *++path == '\\')
		++path;
	return (LPSTR)path;
}

LPCWSTR WINAPI PathFindSuffixArrayW(LPCWSTR path, const LPCWSTR *suffixes, int count)
{
	const int length = path ? lstrlenW(path) : 0;
	for (int at = 0; path && at < count; ++at) {
		const int size = lstrlenW(suffixes[at]);
		if (size < length && !StrCmpCW(path + length - size, suffixes[at]))
			return suffixes[at];
	}
	return NULL;
}

LPCSTR WINAPI PathFindSuffixArrayA(LPCSTR path, const LPCSTR *suffixes, int count)
{
	const int length = path ? lstrlenA(path) : 0;
	for (int at = 0; path && at < count; ++at) {
		const int size = lstrlenA(suffixes[at]);
		if (size < length && !StrCmpCA(path + length - size, suffixes[at]))
			return suffixes[at];
	}
	return NULL;
}

BOOL WINAPI PathIsSameRootW(LPCWSTR one, LPCWSTR other)
{
	const WCHAR *const past = one && other ? PathSkipRootW(one) : NULL;
	return past && past - one <= PathCommonPrefixW(one, other, NULL) + 1;
}

BOOL WINAPI PathIsSameRootA(LPCSTR one, LPCSTR other)
{
	const char *const past = one && other ? PathSkipRootA(one) : NULL;
	return past && past - one <= PathCommonPrefixA(one, other, NULL) + 1;
}

void WINAPI PathRemoveBlanksW(LPWSTR path)
{
	WCHAR *from = path, *to = path;
	if (!path)
		return;
	while (*from == ' ')
		++from;
	while (*from)
		*to++ = *from++;
	while (to > path && to[-1] == ' ')
		--to;
	*to = 0;
}

void WINAPI PathRemoveBlanksA(LPSTR path)
{
	char *from = path, *to = path;
	if (!path)
		return;
	while (*from == ' ')
		++from;
	while (*from)
		*to++ = *from++;
	while (to > path && to[-1] == ' ')
		--to;
	*to = 0;
}

/* A file looked for by its name in the folders given and then in the system's and those of the search path. */
static BOOL in_folder(const WCHAR *folder, WCHAR *file)
{
	WCHAR path[MAX_PATH];
	if (!PathCombineW(path, folder, file) || !PathFileExistsW(path))
		return FALSE;
	lstrcpyW(file, path);
	return TRUE;
}

BOOL WINAPI PathFindOnPathW(LPWSTR file, LPCWSTR *folders)
{
	WCHAR folder[MAX_PATH];
	if (!file || !PathIsFileSpecW(file))
		return FALSE;
	for (; folders && *folders && **folders; ++folders)
		if (in_folder(*folders, file))
			return TRUE;
	if ((GetSystemDirectoryW(folder, MAX_PATH) && in_folder(folder, file)) || (GetWindowsDirectoryW(folder, MAX_PATH) && in_folder(folder, file)))
		return TRUE;
	const DWORD size = GetEnvironmentVariableW(L"PATH", NULL, 0);
	WCHAR *const all = size ? HeapAlloc(GetProcessHeap(), 0, size * sizeof *all) : NULL;
	BOOL found = FALSE;
	if (all && GetEnvironmentVariableW(L"PATH", all, size))
		for (WCHAR *at = all; *at && !found;) {
			WCHAR *end = at;
			while (*end && *end != ';')
				++end;
			const BOOL last = !*end;
			*end = 0;
			if (end - at < MAX_PATH) {
				lstrcpyW(folder, at);
				PathUnquoteSpacesW(folder);
				found = *folder && in_folder(folder, file);
			}
			at = last ? end : end + 1;
		}
	HeapFree(GetProcessHeap(), 0, all);
	return found;
}

BOOL WINAPI PathFindOnPathA(LPSTR file, LPCSTR *folders)
{
	WCHAR text[MAX_PATH], (*const wide)[MAX_PATH] = HeapAlloc(GetProcessHeap(), 0, 32 * sizeof *wide);
	const WCHAR *list[33];
	int count = 0;
	if (!file || !wide || !SHAnsiToUnicode(file, text, MAX_PATH)) {
		HeapFree(GetProcessHeap(), 0, wide);
		return FALSE;
	}
	for (; folders && folders[count] && *folders[count] && count < 32; ++count) {
		SHAnsiToUnicode(folders[count], wide[count], MAX_PATH);
		list[count] = wide[count];
	}
	list[count] = NULL;
	const BOOL found = PathFindOnPathW(text, list);
	HeapFree(GetProcessHeap(), 0, wide);
	if (found)
		SHUnicodeToAnsi(text, file, MAX_PATH);
	return found;
}

/* ---- patterns ---- */

static BOOL matches(const WCHAR *name, const WCHAR *pattern, const WCHAR *end)
{
	for (; pattern < end; ++pattern, ++name) {
		if (*pattern == '*') {
			while (pattern < end && *pattern == '*')
				++pattern;
			if (pattern == end)
				return TRUE;
			for (; *name; ++name)
				if (matches(name, pattern, end))
					return TRUE;
			return matches(name, pattern, end);
		}
		if (!*name || (*pattern != '?' && CharUpperW((LPWSTR)(ULONG_PTR)*name) != CharUpperW((LPWSTR)(ULONG_PTR)*pattern)))
			return FALSE;
	}
	return !*name;
}

HRESULT WINAPI PathMatchSpecExW(LPCWSTR name, LPCWSTR patterns, DWORD flags)
{
	if (!lstrcmpW(patterns, L"*.*"))
		return S_OK;
	do {
		const WCHAR *end = patterns;
		if (!(flags & PMSF_DONT_STRIP_SPACES))
			while (*patterns == ' ')
				++patterns;
		while (*end && !(flags & PMSF_MULTIPLE && *end == ';'))
			++end;
		if (matches(name, patterns, end))
			return S_OK;
		patterns = *end ? end + 1 : end;
	} while (*patterns);
	return S_FALSE;
}

HRESULT WINAPI PathMatchSpecExA(LPCSTR name, LPCSTR patterns, DWORD flags)
{
	WCHAR file[MAX_PATH * 2], wide[MAX_PATH * 2];
	SHAnsiToUnicode(name, file, ARRAYSIZE(file));
	SHAnsiToUnicode(patterns, wide, ARRAYSIZE(wide));
	return PathMatchSpecExW(file, wide, flags);
}

/* ---- the calls that take text of the ANSI page ---- */

LPSTR WINAPI PathBuildRootA(LPSTR out, int drive)
{
	if (out && drive >= 0 && drive < 26)
		lstrcpyA(out, "A:\\"), *out = (char)('A' + drive);
	return out;
}

BOOL WINAPI PathMakePrettyA(LPSTR path)
{
	WCHAR text[MAX_PATH];
	if (!path)
		return FALSE;
	SHAnsiToUnicode(path, text, MAX_PATH);
	const BOOL changed = PathMakePrettyW(text);
	if (changed)
		SHUnicodeToAnsi(text, path, lstrlenA(path) + 1);
	return changed;
}

BOOL WINAPI PathMakeSystemFolderA(LPCSTR path)
{
	WCHAR text[MAX_PATH];
	return path && SHAnsiToUnicode(path, text, MAX_PATH) && PathMakeSystemFolderW(text);
}

BOOL WINAPI PathUnmakeSystemFolderA(LPCSTR path)
{
	WCHAR text[MAX_PATH];
	return path && SHAnsiToUnicode(path, text, MAX_PATH) && PathUnmakeSystemFolderW(text);
}

int WINAPI PathParseIconLocationA(LPSTR location)
{
	WCHAR text[MAX_PATH + 16];
	if (!location)
		return 0;
	SHAnsiToUnicode(location, text, ARRAYSIZE(text));
	const int index = PathParseIconLocationW(text);
	SHUnicodeToAnsi(text, location, lstrlenA(location) + 1);
	return index;
}

BOOL WINAPI PathRenameExtensionA(LPSTR path, LPCSTR extension)
{
	const char *const old = path && extension ? PathFindExtensionA(path) : NULL;
	if (!old || old - path + lstrlenA(extension) >= MAX_PATH)
		return FALSE;
	lstrcpyA(path + (old - path), extension);
	return TRUE;
}

BOOL WINAPI PathUnExpandEnvStringsA(LPCSTR path, LPSTR out, UINT room)
{
	WCHAR text[TEXT_ROOM], shorter[TEXT_ROOM];
	char result[TEXT_ROOM];
	if (!path || !out)
		return FALSE;
	SHAnsiToUnicode(path, text, ARRAYSIZE(text));
	if (!PathUnExpandEnvStringsW(text, shorter, ARRAYSIZE(shorter)))
		return FALSE;
	SHUnicodeToAnsi(shorter, result, sizeof result);
	if ((UINT)lstrlenA(result) >= room)
		return FALSE;
	lstrcpyA(out, result);
	return TRUE;
}

void WINAPI PathUndecorateA(LPSTR path)
{
	WCHAR text[MAX_PATH];
	if (!path)
		return;
	SHAnsiToUnicode(path, text, MAX_PATH);
	PathUndecorateW(text);
	SHUnicodeToAnsi(text, path, lstrlenA(path) + 1);
}
