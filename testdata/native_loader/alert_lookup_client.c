#include <windows.h>

// Look up native waits by name without an import that would add the export to ntdll.
typedef LONG NTSTATUS;

int raven_entry(void)
{
	HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	NTSTATUS (NTAPI *wait_alert)(const void *, const LARGE_INTEGER *) = (void *)GetProcAddress(ntdll, "NtWaitForAlertByThreadId");
	NTSTATUS (NTAPI *alert)(ULONG_PTR) = (void *)GetProcAddress(ntdll, "NtAlertThreadByThreadId");
	NTSTATUS (NTAPI *delay)(BOOLEAN, const LARGE_INTEGER *) = (void *)GetProcAddress(ntdll, "NtDelayExecution");
	const LARGE_INTEGER one_second = {.QuadPart = -10000000}, twenty_ms = {.QuadPart = -200000}, now = {.QuadPart = 0};
	if (!wait_alert || !alert || !delay)
		return 1;
	if (delay(FALSE, &now) != 0)
		return 4;
	if (alert(GetCurrentThreadId()) != 0 || wait_alert(NULL, &one_second) != 0x101)
		return 2;
	return wait_alert(NULL, &twenty_ms) == 0x102 ? 0 : 3;
}
