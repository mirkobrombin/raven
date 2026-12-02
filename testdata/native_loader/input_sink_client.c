// win32u's NtCreateCompositionInputSink, which Windows does not document and the Windows App SDK's input asks for: win32u is loaded
// with user32, the call takes a description that starts with its size and gives a handle the program closes, and a description of
// another size is refused. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef LONG (WINAPI *create_sink)(void *, HANDLE *);

int raven_entry(void)
{
	if (!GetModuleHandleW(L"user32.dll"))
		LoadLibraryW(L"user32.dll");
	HMODULE win32u = GetModuleHandleW(L"win32u.dll");
	if (!win32u)
		return 1;
	create_sink create = (create_sink)GetProcAddress(win32u, "NtCreateCompositionInputSink");
	if (!create)
		return 2;
	ULONG_PTR description[0xe8 / sizeof(ULONG_PTR)] = {0};
	description[0] = 0xe8;
	description[0x80 / sizeof(ULONG_PTR)] = (ULONG_PTR)GetDesktopWindow();
	HANDLE sink = NULL;
	if (create(description, &sink) < 0 || !sink)
		return 3;
	if (!CloseHandle(sink))
		return 4;
	description[0] = 8;
	sink = NULL;
	if (create(description, &sink) != (LONG)0xc000000d || sink)
		return 5;
	return 0;
}
