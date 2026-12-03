// ResolveDelayLoadedAPI in a 32-bit program, as XAML resolves its delay-loaded imports one at a time: the thunk it is given gets the
// function, the module handle its four bytes, and the thunk after it and the word after the handle stay as they were. The exit code
// names the first check that failed.
#include <windows.h>

struct by_name {
	WORD hint;
	char name[32];
};

struct delay_descriptor {
	DWORD attributes, name, handle, table, names, bound, unload, stamp;
};

static char library_name[] = "version.dll";
static struct by_name first = {0, "GetFileVersionInfoSizeW"}, second = {0, "VerQueryValueW"};
static DWORD handle_words[2] = {0, 0x5a5a5a5a};
static DWORD thunks[3] = {0x11111111, 0x22222222, 0};
static DWORD names[3];
static struct delay_descriptor descriptor;

typedef FARPROC (WINAPI *resolve_call)(void *, const struct delay_descriptor *, void *, void *, DWORD *, DWORD);

int raven_entry(void)
{
	const ULONG_PTR base = (ULONG_PTR)GetModuleHandleW(NULL);
	names[0] = (DWORD)((ULONG_PTR)&first - base);
	names[1] = (DWORD)((ULONG_PTR)&second - base);
	descriptor.attributes = 1;
	descriptor.name = (DWORD)((ULONG_PTR)library_name - base);
	descriptor.handle = (DWORD)((ULONG_PTR)handle_words - base);
	descriptor.table = (DWORD)((ULONG_PTR)thunks - base);
	descriptor.names = (DWORD)((ULONG_PTR)names - base);
	HMODULE kernel = LoadLibraryW(L"kernelbase.dll");
	resolve_call resolve = kernel ? (resolve_call)GetProcAddress(kernel, "ResolveDelayLoadedAPI") : NULL;
	if (!resolve)
		return 1;
	FARPROC found = resolve((void *)base, &descriptor, NULL, NULL, &thunks[0], 0);
	HMODULE version = GetModuleHandleW(L"version.dll");
	if (!found || !version || found != GetProcAddress(version, "GetFileVersionInfoSizeW") || thunks[0] != (DWORD)(ULONG_PTR)found)
		return 2;
	if (thunks[1] != 0x22222222)
		return 3;
	if (handle_words[0] != (DWORD)(ULONG_PTR)version || handle_words[1] != 0x5a5a5a5a)
		return 4;
	found = resolve((void *)base, &descriptor, NULL, NULL, &thunks[1], 0);
	if (!found || found != GetProcAddress(version, "VerQueryValueW") || thunks[1] != (DWORD)(ULONG_PTR)found || thunks[2])
		return 5;
	return 0;
}
