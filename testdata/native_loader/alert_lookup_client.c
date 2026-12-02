#include <windows.h>

// NtWaitForAlertByThreadId and NtAlertThreadByThreadId found by name in a program that does not import them, as programs that fall back to
// keyed events on older systems look them up: an alert sent first ends the wait at once, and a wait with no alert times out. Returns 0,
// or the number of the check that failed.
typedef LONG NTSTATUS;

int raven_entry(void)
{
	HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	NTSTATUS (NTAPI *wait_alert)(const void *, const LARGE_INTEGER *) = (void *)GetProcAddress(ntdll, "NtWaitForAlertByThreadId");
	NTSTATUS (NTAPI *alert)(ULONG_PTR) = (void *)GetProcAddress(ntdll, "NtAlertThreadByThreadId");
	const LARGE_INTEGER one_second = {.QuadPart = -10000000}, twenty_ms = {.QuadPart = -200000};
	if (!wait_alert || !alert)
		return 1;
	if (alert(GetCurrentThreadId()) != 0 || wait_alert(NULL, &one_second) != 0x101)
		return 2;
	return wait_alert(NULL, &twenty_ms) == 0x102 ? 0 : 3;
}
