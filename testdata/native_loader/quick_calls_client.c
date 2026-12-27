#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Calls games make for every frame: environment variables, read by two threads while a third changes them, the frequency of the
 * performance counter, the native sleep, and calls with ANSI text. Returns 0, or the number of the check that failed. */

static volatile LONG wrong, stop;

static BOOL same(const char *left, const char *right)
{
	while (*left && *left == *right) ++left, ++right;
	return *left == *right;
}

static DWORD WINAPI reader(LPVOID unused)
{
	char value[32];
	WCHAR wide[32];
	(void)unused;
	for (int step = 0; step < 20000; ++step) {
		const DWORD size = GetEnvironmentVariableA("raven_changing", value, sizeof value);
		if (size != 3 || (!same(value, "one") && !same(value, "two"))) InterlockedIncrement(&wrong);
		if (GetEnvironmentVariableW(L"RAVEN_FIXED", wide, 32) != 5 || wide[4] != L'd') InterlockedIncrement(&wrong);
	}
	return 0;
}

static DWORD WINAPI writer(LPVOID unused)
{
	(void)unused;
	for (int step = 0; !stop; ++step) SetEnvironmentVariableA("RAVEN_CHANGING", step & 1 ? "one" : "two");
	return 0;
}

int __stdcall raven_entry(void)
{
	char text[MAX_PATH], small[4];
	SetLastError(0);
	if (GetEnvironmentVariableA("RAVEN_NOT_THERE", text, sizeof text) || GetLastError() != ERROR_ENVVAR_NOT_FOUND) return 1;
	if (!SetEnvironmentVariableA("Raven_Fixed", "fixed") || !SetEnvironmentVariableW(L"RAVEN_CHANGING", L"one")) return 2;
	if (GetEnvironmentVariableA("RAVEN_FIXED", small, sizeof small) != 6 || GetEnvironmentVariableA("RAVEN_FIXED", NULL, 0) != 6) return 3;
	if (GetEnvironmentVariableA("raven_fixed", text, 6) != 5 || !same(text, "fixed")) return 4;
	HANDLE readers[2] = {CreateThread(NULL, 0, reader, NULL, 0, NULL), CreateThread(NULL, 0, reader, NULL, 0, NULL)};
	HANDLE changer = CreateThread(NULL, 0, writer, NULL, 0, NULL);
	if (WaitForMultipleObjects(2, readers, TRUE, 60000) != WAIT_OBJECT_0) return 5;
	stop = 1;
	if (WaitForSingleObject(changer, 10000) != WAIT_OBJECT_0 || wrong) return 6;
	if (!SetEnvironmentVariableA("RAVEN_FIXED", NULL) || GetEnvironmentVariableA("RAVEN_FIXED", text, sizeof text)) return 7;
	LARGE_INTEGER frequency = {{0, 0}}, before, after;
	if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart != 10000000) return 8;
	LONG(NTAPI *delay)(BOOLEAN, const LARGE_INTEGER *) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtDelayExecution");
	const LARGE_INTEGER wait = {.QuadPart = -200000};
	if (!delay) return 9;
	QueryPerformanceCounter(&before);
	if (delay(FALSE, &wait)) return 10;
	QueryPerformanceCounter(&after);
	if (after.QuadPart - before.QuadPart < 190000) return 11;
	for (int step = 0; step < 2000; ++step) {
		char *part = NULL;
		if (GetFullPathNameA("C:\\windows\\..\\some folder\\file.txt", sizeof text, text, &part) != 23 || !same(text, "C:\\some folder\\file.txt") ||
			part != text + 15)
			return 12;
	}
	static char large[70000];
	if (GetFullPathNameA("C:\\x", sizeof large, large, NULL) != 4 || !same(large, "C:\\x")) return 13;
	return 0;
}
