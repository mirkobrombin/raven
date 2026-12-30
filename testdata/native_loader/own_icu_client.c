// A program with an icuuc.dll of its own beside it, that library (OWN_LIBRARY), and a program without one (NO_LIBRARY).
#include <windows.h>

#ifdef OWN_LIBRARY
__declspec(dllexport) int __cdecl own_library(void)
{
	return 7;
}
#elif defined(NO_LIBRARY)
__declspec(dllimport) int RavenNeverThere(void);

int raven_entry(void)
{
	/* The program starts although icuin.dll lacks this function. */
	int (*volatile never)(void) = RavenNeverThere;
	/* The system directory held an icuuc.dll without the converters, as an older runtime leaves it. */
	const HMODULE library = LoadLibraryW(L"icuuc.dll");
	return !never ? 4 : !library ? 5 : GetProcAddress(library, "ucnv_open") ? 0 : 6;
}
#else
__declspec(dllimport) int __cdecl own_library(void);

int raven_entry(void)
{
	const HMODULE library = LoadLibraryW(L"icuuc.dll");
	if (!library || !GetProcAddress(library, "own_library"))
		return 1;
	if (own_library() != 7)
		return 2;
	/* The one of Windows still stands in the system directory. */
	WCHAR path[MAX_PATH + 16];
	UINT length = GetSystemDirectoryW(path, MAX_PATH);
	for (const WCHAR *name = L"\\icuuc.dll"; (path[length] = *name); ++name)
		++length;
	return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ? 3 : 0;
}
#endif
