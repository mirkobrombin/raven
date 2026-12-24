#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int raven_entry(void)
{
	HRESULT (WINAPI *append)(WCHAR *, size_t, const WCHAR *) =
		(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "PathCchAppend");
	if (!append)
		return 1;
	WCHAR path[MAX_PATH] = L"C:\\root";
	if (append(path, ARRAYSIZE(path), L"part\\file.txt") || lstrcmpW(path, L"C:\\root\\part\\file.txt"))
		return 2;
	if (append(path, ARRAYSIZE(path), L"\\\\server\\share\\file.txt") || lstrcmpW(path, L"\\\\server\\share\\file.txt"))
		return 3;
	WCHAR small[5] = L"C:\\a";
	if (SUCCEEDED(append(small, ARRAYSIZE(small), L"file.txt")) || lstrcmpW(small, L"C:\\a"))
		return 4;
	if (append(NULL, ARRAYSIZE(path), L"file.txt") != E_INVALIDARG || append(path, 0, L"file.txt") != E_INVALIDARG ||
		append(path, ARRAYSIZE(path), NULL) != E_INVALIDARG)
		return 5;
	WCHAR long_part[MAX_PATH];
	for (size_t at = 0; at < ARRAYSIZE(long_part) - 1; ++at)
		long_part[at] = L'a';
	long_part[ARRAYSIZE(long_part) - 1] = 0;
	if (append(path, ARRAYSIZE(path), long_part) != HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE) ||
		lstrcmpW(path, L"\\\\server\\share\\file.txt"))
		return 6;

	HMODULE path_api = LoadLibraryW(L"api-ms-win-core-path-l1-1-0.dll");
	HRESULT (WINAPI *combine)(WCHAR *, size_t, const WCHAR *, const WCHAR *) =
		(void *)GetProcAddress(path_api, "PathCchCombine");
	HRESULT (WINAPI *remove)(WCHAR *, size_t) =
		(void *)GetProcAddress(path_api, "PathCchRemoveFileSpec");
	if (!combine || !remove)
		return 7 + !combine + 2 * !remove;
	if (combine(path, ARRAYSIZE(path), L"C:\\root\\part", L"\\media\\..\\file.txt") ||
		lstrcmpW(path, L"C:\\file.txt"))
		return 11;
	if (remove(path, ARRAYSIZE(path)) || lstrcmpW(path, L"C:\\") ||
		remove(path, ARRAYSIZE(path)) != S_FALSE || lstrcmpW(path, L"C:\\"))
		return 12;
	if (combine(path, ARRAYSIZE(path), NULL, NULL) || lstrcmpW(path, L"\\") ||
		SUCCEEDED(combine(small, ARRAYSIZE(small), L"C:\\root", L"file.txt")))
		return 13;
	if (combine(NULL, ARRAYSIZE(path), L"C:\\root", L"file.txt") != E_INVALIDARG ||
		remove(path, 0) != E_INVALIDARG)
		return 14;
	if (combine(path, ARRAYSIZE(path), L"C:\\root", long_part) != HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE))
		return 15;
	HRESULT (WINAPI *combine_ex)(WCHAR *, size_t, const WCHAR *, const WCHAR *, ULONG) =
		(void *)GetProcAddress(path_api, "PathCchCombineEx");
	if (!combine_ex)
		return 16;
	if (combine_ex(path, ARRAYSIZE(path), L"C:\\root\\part", L"..\\file.txt", 0) ||
		lstrcmpW(path, L"C:\\root\\file.txt"))
		return 17;
	if (combine_ex(small, ARRAYSIZE(small), L"C:\\root", L"file.txt", 0) != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) ||
		small[0] || combine_ex(NULL, ARRAYSIZE(path), L"C:\\root", L"file.txt", 0) != E_INVALIDARG)
		return 18;
	// The extension: found at its dot (or at the end), added only where there is none, removed, and renamed with or without a dot.
	HRESULT (WINAPI *find)(const WCHAR *, size_t, const WCHAR **) = (void *)GetProcAddress(path_api, "PathCchFindExtension");
	HRESULT (WINAPI *add)(WCHAR *, size_t, const WCHAR *) = (void *)GetProcAddress(path_api, "PathCchAddExtension");
	HRESULT (WINAPI *strip)(WCHAR *, size_t) = (void *)GetProcAddress(path_api, "PathCchRemoveExtension");
	HRESULT (WINAPI *rename)(WCHAR *, size_t, const WCHAR *) = (void *)GetProcAddress(path_api, "PathCchRenameExtension");
	if (!find || !add || !strip || !rename)
		return 19;
	WCHAR named[MAX_PATH] = L"C:\\dir.d\\resources.pri";
	const WCHAR *extension = NULL;
	if (find(named, ARRAYSIZE(named), &extension) || extension != named + 18)
		return 20;
	if (rename(named, ARRAYSIZE(named), L"mrm") || lstrcmpW(named, L"C:\\dir.d\\resources.mrm") ||
		rename(named, ARRAYSIZE(named), L".pri") || lstrcmpW(named, L"C:\\dir.d\\resources.pri"))
		return 21;
	if (add(named, ARRAYSIZE(named), L".txt") != S_FALSE || strip(named, ARRAYSIZE(named)) || lstrcmpW(named, L"C:\\dir.d\\resources") ||
		strip(named, ARRAYSIZE(named)) != S_FALSE)
		return 22;
	if (find(named, ARRAYSIZE(named), &extension) || extension != named + 18 || *extension)
		return 23;
	if (add(named, ARRAYSIZE(named), L"txt") || lstrcmpW(named, L"C:\\dir.d\\resources.txt"))
		return 24;
	WCHAR tight[12] = L"C:\\file.a";
	if (rename(tight, ARRAYSIZE(tight), L".long") != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) || lstrcmpW(tight, L"C:\\file.a") ||
		rename(NULL, ARRAYSIZE(tight), L"a") != E_INVALIDARG)
		return 25;
	// The backslash at the end: S_FALSE where nothing changes, the root keeps its own, and the Ex forms tell the end and the room left.
	HRESULT (WINAPI *close)(WCHAR *, size_t) = (void *)GetProcAddress(path_api, "PathCchAddBackslash");
	HRESULT (WINAPI *close_ex)(WCHAR *, size_t, WCHAR **, size_t *) = (void *)GetProcAddress(path_api, "PathCchAddBackslashEx");
	HRESULT (WINAPI *open)(WCHAR *, size_t) = (void *)GetProcAddress(path_api, "PathCchRemoveBackslash");
	HRESULT (WINAPI *open_ex)(WCHAR *, size_t, WCHAR **, size_t *) = (void *)GetProcAddress(path_api, "PathCchRemoveBackslashEx");
	if (!close || !close_ex || !open || !open_ex)
		return 26;
	WCHAR folder[8] = L"C:\\ab", *end = NULL;
	size_t left = 0;
	if (close_ex(folder, ARRAYSIZE(folder), &end, &left) || lstrcmpW(folder, L"C:\\ab\\") || end != folder + 6 || left != 2 ||
		close(folder, ARRAYSIZE(folder)) != S_FALSE)
		return 27;
	if (open(folder, ARRAYSIZE(folder)) || lstrcmpW(folder, L"C:\\ab") || open_ex(folder, ARRAYSIZE(folder), &end, &left) != S_FALSE ||
		end != folder + 5 || left != 3)
		return 28;
	if (close(folder, 6) != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) || close(NULL, 6) != E_INVALIDARG)
		return 29;
	folder[3] = 0;
	if (open(folder, ARRAYSIZE(folder)) != S_FALSE || lstrcmpW(folder, L"C:\\"))
		return 30;
	HRESULT (WINAPI *allocate)(const WCHAR *, const WCHAR *, ULONG, WCHAR **) = (void *)GetProcAddress(path_api, "PathAllocCombine");
	WCHAR *made = NULL;
	if (!allocate || allocate(L"C:\\root\\part", L"..\\file.txt", 0, &made) || lstrcmpW(made, L"C:\\root\\file.txt"))
		return 31;
	LocalFree(made);
	if (allocate(L"C:\\root", long_part, 0, &made) != HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE) || made ||
		allocate(L"C:\\root", long_part, 1, &made) || lstrlenW(made) != 8 + MAX_PATH - 1 || allocate(NULL, NULL, 0, &made) != E_INVALIDARG)
		return 32;
	return 0;
}
