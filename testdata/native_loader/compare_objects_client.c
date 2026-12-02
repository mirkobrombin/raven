// CompareObjectHandles and NtCompareObjects tell whether two handles stand for the same object, as a duplicate does and another object
// of the same kind does not. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef BOOL (WINAPI *compare_handles)(HANDLE, HANDLE);
typedef LONG (WINAPI *compare_objects)(HANDLE, HANDLE);

int raven_entry(void)
{
	compare_handles compare = (compare_handles)GetProcAddress(LoadLibraryW(L"kernelbase.dll"), "CompareObjectHandles");
	compare_objects nt_compare = (compare_objects)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCompareObjects");
	if (!compare || !nt_compare)
		return 1;
	HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL), other = CreateEventW(NULL, TRUE, FALSE, NULL), copy = NULL;
	if (!DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS) || copy == event)
		return 2;
	if (!compare(event, event) || !compare(event, copy) || nt_compare(copy, event) != 0)
		return 3;
	// STATUS_NOT_SAME_OBJECT, ERROR_NOT_SAME_OBJECT.
	SetLastError(0);
	if (compare(event, other) || GetLastError() != 1656 || nt_compare(event, other) != (LONG)0xc00001ac)
		return 4;
	SetLastError(0);
	if (compare(event, (HANDLE)(ULONG_PTR)0x7ff0) || GetLastError() != ERROR_INVALID_HANDLE || nt_compare(event, NULL) != (LONG)0xc0000008)
		return 5;
	if (!compare(GetCurrentProcess(), GetCurrentProcess()))
		return 6;
	CloseHandle(copy);
	CloseHandle(other);
	CloseHandle(event);
	return 0;
}
