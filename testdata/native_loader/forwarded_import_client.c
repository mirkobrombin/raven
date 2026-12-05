/* A library loaded after start imports a function that Microsoft.Internal.FrameworkUdk.dll forwards to bcp47langs.dll, which the loader
   brings in to resolve it, as Windows does. The exit code names the first check that failed. */
#include <windows.h>

typedef HRESULT (*forwarded_function)(SIZE_T *);

int raven_entry(void)
{
	WCHAR path[MAX_PATH];
	SIZE_T required = 0;
	DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
	if (!length || length >= MAX_PATH)
		return 1;
	while (length && path[length - 1] != L'\\')
		--length;
	lstrcpyW(path + length, L"forwarded-import.dll");
	HMODULE library = LoadLibraryW(path);
	if (!library)
		return 2;
	forwarded_function languages = (forwarded_function)(void *)GetProcAddress(library, "forwarded_languages");
	if (!languages)
		return 3;
	if (FAILED(languages(&required)) || !required)
		return 4;
	if (!GetModuleHandleW(L"bcp47langs.dll"))
		return 5;
	return 0;
}
