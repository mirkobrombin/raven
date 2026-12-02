#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <imm.h>

// Turning input methods off, as WinUI 3 does before it makes its windows: for a thread, for the whole process (-1) and, with
// ImmDisableLegacyIME, the input methods of older Windows. Each reports success. The exit code names the first check that failed.

__declspec(dllimport) BOOL WINAPI ImmDisableLegacyIME(void);

int raven_entry(void)
{
	if (!ImmDisableIME(GetCurrentThreadId()))
		return 1;
	if (!ImmDisableIME((DWORD)-1))
		return 2;
	if (!ImmDisableLegacyIME())
		return 3;
	return 0;
}
