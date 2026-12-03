// A library loaded once, by its name or as an import, is the same image when the program asks for it by its full path, as Windows keeps one
// image per file: WinUI loads CoreMessagingXP by its path after its own libraries imported it. The exit code names the first check that failed.
#include <windows.h>

__declspec(dllimport) LONG path_once_next(void);

static int same_by_path(const wchar_t *name, DWORD flags)
{
	HMODULE known = GetModuleHandleW(name);
	wchar_t path[MAX_PATH];
	if (!known || !GetModuleFileNameW(known, path, MAX_PATH))
		return 0;
	HMODULE again = LoadLibraryExW(path, NULL, flags);
	return again == known && FreeLibrary(again);
}

int raven_entry(void)
{
	if (path_once_next() != 1)
		return 1;
	if (!same_by_path(L"path-once-import.dll", LOAD_WITH_ALTERED_SEARCH_PATH) || !same_by_path(L"path-once-import.dll", 0))
		return 2;
	if (path_once_next() != 2)
		return 3;
	HMODULE later = LoadLibraryW(L"path-once-later.dll");
	if (!later)
		return 4;
	if (!same_by_path(L"path-once-later.dll", LOAD_WITH_ALTERED_SEARCH_PATH))
		return 5;
	return 0;
}
