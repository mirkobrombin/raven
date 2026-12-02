// The C runtime string functions ntdll publishes, which libraries of the Windows App SDK import from it rather than from a C runtime,
// and on 64-bit Windows the stack probe, which keeps every register but r10 and r11. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static void *native(const char *name) { return (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name); }

int raven_entry(void)
{
	size_t (__cdecl *length)(const WCHAR *) = native("wcslen");
	int (__cdecl *compare)(const WCHAR *, const WCHAR *, size_t) = native("wcsncmp");
	int (__cdecl *compare_case)(const WCHAR *, const WCHAR *) = native("_wcsicmp");
	int (__cdecl *space)(WCHAR) = native("iswspace");
	int (__cdecl *copy)(char *, size_t, const char *) = native("strcpy_s");
	if (!length || !compare || !compare_case || !space || !copy)
		return 1;
	if (length(L"pointer") != 7 || length(L"") || compare(L"abcd", L"abce", 3) || compare(L"abcd", L"abce", 4) >= 0)
		return 2;
	if (compare_case(L"Pointer", L"pOINTER") || compare_case(L"a", L"B") >= 0 || compare_case(L"b", L"A") <= 0)
		return 3;
	if (!space(L' ') || !space(L'\t') || !space(0x3000) || space(L'x'))
		return 4;
	char target[6] = "xxxxx";
	if (copy(target, sizeof target, "touch") || lstrcmpA(target, "touch") || copy(target, 3, "touch") != 34 || target[0] ||
		copy(NULL, 3, "a") != 22)
		return 5;
#ifdef _WIN64
	void *probe = native("__chkstk");
	if (!probe)
		return 6;
	UINT64 kept, other = 0x1234;
	__asm__ volatile("movq $0x3000, %%rax\n\tcallq *%2\n\tmovq %%rax, %0" : "=r"(kept), "+r"(other) : "r"(probe) : "rax", "r10", "r11", "memory", "cc");
	if (kept != 0x3000 || other != 0x1234)
		return 7;
#endif
	return 0;
}
