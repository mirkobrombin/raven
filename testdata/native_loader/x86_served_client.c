#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Calls the runtime answers while the program waits in their stubs: every answer, the registers and the stack around a call, a call the
 * runtime declines, and several threads making them at once. Returns 0, or the number of the check that failed. */

static CRITICAL_SECTION guard;
static HANDLE held, leave;
static DWORD slot;
static volatile LONG counter, wrong;

static DWORD WINAPI hold(LPVOID parameter)
{
	(void)parameter;
	EnterCriticalSection(&guard);
	SetEvent(held);
	WaitForSingleObject(leave, 10000);
	counter = 1;
	LeaveCriticalSection(&guard);
	return 0;
}

static DWORD WINAPI work(LPVOID parameter)
{
	const DWORD index = (DWORD)(DWORD_PTR)parameter;
	TlsSetValue(slot, (void *)(DWORD_PTR)(index + 100));
	for (DWORD step = 0; step < 800; ++step) {
		SetLastError(index * 10000 + step);
		if (MulDiv((int)step, 6, 3) != (int)step * 2 || GetLastError() != index * 10000 + step) InterlockedIncrement(&wrong);
		EnterCriticalSection(&guard);
		const LONG seen = counter;
		if (lstrlenW(L"seven..") != 7) InterlockedIncrement(&wrong);
		counter = seen + 1;
		LeaveCriticalSection(&guard);
		if ((DWORD)(DWORD_PTR)TlsGetValue(slot) != index + 100) InterlockedIncrement(&wrong);
	}
	return 0;
}

/* EBX, ESI, EDI, EBP and ESP are the caller's after a call. */
static int registers_kept(void)
{
	const FARPROC call = GetProcAddress(GetModuleHandleA("kernel32.dll"), "MulDiv");
	DWORD result, ebx = 0x11111111, esi = 0x22222222, edi = 0x33333333, moved;
	__asm__ volatile("pushl %%ebp\n\tmovl %%esp, %%ebp\n\tpushl $5\n\tpushl $30\n\tpushl $7\n\tcall *%%eax\n\tmovl %%ebp, %%edx\n\t"
		"subl %%esp, %%edx\n\tmovl %%ebp, %%esp\n\tpopl %%ebp"
		: "=a"(result), "+b"(ebx), "+S"(esi), "+D"(edi), "=d"(moved) : "0"(call) : "ecx", "memory", "cc");
	return result == 42 && ebx == 0x11111111 && esi == 0x22222222 && edi == 0x33333333 && !moved;
}

static int texts(void)
{
	WCHAR wide[16], upper[16];
	char narrow[16];
	if (MultiByteToWideChar(CP_ACP, 0, "Raven", -1, wide, 16) != 6 || lstrlenW(wide) != 5) return 10;
	if (LCMapStringW(LOCALE_USER_DEFAULT, LCMAP_UPPERCASE, wide, -1, upper, 16) != 6 || upper[1] != 'A') return 11;
	if (WideCharToMultiByte(CP_ACP, 0, upper, -1, narrow, 16, NULL, NULL) != 6 || lstrcmpA(narrow, "RAVEN")) return 12;
	if (lstrcmpiA(narrow, "raven") || lstrcmpW(wide, upper) == 0 || lstrcmpiW(wide, upper)) return 13;
	if (lstrlenA("four") != 4 || lstrlenW(NULL) != 0) return 14;
	if (MultiByteToWideChar(CP_UTF8, 0, "ab\xc3\xa9", 4, wide, 16) != 3 || wide[2] != 0xe9 || MultiByteToWideChar(CP_UTF8, 0, "four", 4, NULL, 0) != 4) return 16;
	if (WideCharToMultiByte(CP_UTF8, 0, wide, 3, narrow, 16, NULL, NULL) != 4 || (BYTE)narrow[3] != 0xa9) return 17;
	if (LCMapStringW(LOCALE_USER_DEFAULT, LCMAP_LOWERCASE, L"A[Z\xc9", 4, upper, 16) != 4 || upper[0] != 'a' || upper[1] != '[' || upper[3] != 0xe9) return 19;
	if (LCMapStringW(LOCALE_USER_DEFAULT, LCMAP_LOWERCASE, L"A[Z", 3, upper, 16) != 3 || upper[1] != '[' || upper[2] != 'z') return 26;
	SetLastError(0);
	if (MultiByteToWideChar(CP_ACP, 0, "seven..", -1, wide, 4) || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return 18;
	if (CompareStringW(LOCALE_USER_DEFAULT, 0, wide, -1, L"Raven", -1) != CSTR_EQUAL) return 15;
	return 0;
}

static int drawing(void)
{
	const HDC dc = CreateCompatibleDC(NULL);
	SIZE size = {0, 0}, longer = {0, 0};
	TEXTMETRICW metrics;
	const HFONT font = GetStockObject(DEFAULT_GUI_FONT), first = SelectObject(dc, font);
	if (!dc || !font || !first || SelectObject(dc, font) != font) return 20;
	if (!GetTextExtentPoint32W(dc, L"ab", 2, &size) || !GetTextExtentPoint32W(dc, L"abab", 4, &longer)) return 21;
	if (size.cx <= 0 || longer.cx <= size.cx || longer.cy != size.cy) return 22;
	if (!GetTextMetricsW(dc, &metrics) || metrics.tmHeight != size.cy) return 23;
	if (GetDeviceCaps(dc, LOGPIXELSX) <= 0 || GetSystemMetrics(SM_CXSCREEN) <= 0 || IsWindow((HWND)1)) return 24;
	SetTextColor(dc, RGB(1, 2, 3));
	if (SetTextColor(dc, 0) != RGB(1, 2, 3)) return 25;
	SelectObject(dc, first);
	DeleteDC(dc);
	return 0;
}

void raven_entry(void)
{
	HANDLE threads[4];
	DWORD id;
	int failed = registers_kept() ? 0 : 1;
	InitializeCriticalSection(&guard);
	slot = TlsAlloc();
	if (!failed) failed = texts();
	if (!failed) failed = drawing();
	held = CreateEventW(NULL, FALSE, FALSE, NULL);
	leave = CreateEventW(NULL, FALSE, FALSE, NULL);
	const HANDLE holder = CreateThread(NULL, 0, hold, NULL, 0, &id);
	WaitForSingleObject(held, 10000);
	if (!failed && TryEnterCriticalSection(&guard)) failed = 2;
	SetEvent(leave);
	/* The lock is taken: the call waits for the other thread. */
	EnterCriticalSection(&guard);
	if (!failed && counter != 1) failed = 3;
	counter = 0;
	LeaveCriticalSection(&guard);
	WaitForSingleObject(holder, 10000);
	for (DWORD index = 0; index < 4; ++index) threads[index] = CreateThread(NULL, 0, work, (void *)(DWORD_PTR)index, 0, &id);
	if (!failed && WaitForMultipleObjects(4, threads, TRUE, 60000) != WAIT_OBJECT_0) failed = 4;
	if (!failed && (wrong || counter != 3200)) failed = 5;
	ExitProcess((UINT)failed);
}
