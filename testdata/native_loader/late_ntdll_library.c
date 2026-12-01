#include <windows.h>

// A library a program loads after it started, importing from ntdll.dll what clr.dll of the .NET Framework 4 imports from it and the
// program itself does not, for late_ntdll_client.c.
NTSYSAPI VOID NTAPI RtlInitializeCriticalSection(RTL_CRITICAL_SECTION *section);
NTSYSAPI VOID NTAPI RtlEnterCriticalSection(RTL_CRITICAL_SECTION *section);
NTSYSAPI VOID NTAPI RtlLeaveCriticalSection(RTL_CRITICAL_SECTION *section);
NTSYSAPI VOID NTAPI RtlDeleteCriticalSection(RTL_CRITICAL_SECTION *section);
NTSYSAPI LONG NTAPI NtYieldExecution(void);
NTSYSAPI ULONG NTAPI vDbgPrintExWithPrefix(const char *prefix, ULONG component, ULONG level, const char *format, va_list arguments);

BOOL WINAPI raven_library_entry(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	return TRUE;
}

static ULONG print(const char *format, ...)
{
	va_list arguments;
	va_start(arguments, format);
	const ULONG status = vDbgPrintExWithPrefix("late: ", 101, 3, format, arguments);
	va_end(arguments);
	return status;
}

__declspec(dllexport) int late_ntdll_value(void)
{
	RTL_CRITICAL_SECTION section;
	RtlInitializeCriticalSection(&section);
	RtlEnterCriticalSection(&section);
	const int owned = section.RecursionCount == 1;
	RtlLeaveCriticalSection(&section);
	RtlDeleteCriticalSection(&section);
	if (!owned)
		return 1;
	const LONG yielded = NtYieldExecution();
	if (yielded != 0 && yielded != 0x40000024)
		return 2;
	return print("%d\n", 1) ? 3 : 42;
}
