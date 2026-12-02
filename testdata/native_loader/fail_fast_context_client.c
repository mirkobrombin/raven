#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// The fail fast of the Windows Runtime as WinUI 3 reaches it, by name from combase.dll: both forms are there, and the second ends the
// process at once with a stowed exception (0xC000027B) for the error it is given. Reaching the end is a failure.

typedef void (WINAPI *fail_fast)(HRESULT);
typedef void (WINAPI *fail_fast_internal)(HRESULT, ULONG, void *);

int raven_entry(void)
{
	HMODULE combase = LoadLibraryW(L"combase.dll");
	if (!combase || !GetProcAddress(combase, "RoFailFastWithErrorContext"))
		return 1;
	fail_fast_internal internal = (fail_fast_internal)GetProcAddress(combase, "RoFailFastWithErrorContextInternal2");
	if (!internal)
		return 2;
	internal(E_FAIL, 0, NULL);
	return 3;
}
