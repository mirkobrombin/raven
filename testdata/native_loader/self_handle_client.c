#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* DuplicateHandle of GetCurrentProcess() or GetCurrentThread() into another process, in the order the NSIS UAC plugin's elevated
   instance and the installer that started it use: the child opens the parent, copies its own process pseudo handle into it and sends
   the value to the parent's window with SendMessage; while the child waits there, the parent duplicates an event into the child through
   that copy and answers its value, and the child sets the event. A second child copies its thread pseudo handle into the parent and
   exits with the value; a third, which opened the parent without PROCESS_DUP_HANDLE, takes no copy. Children exit with a value or with
   the high bit and the error. A code that is not zero names the check that failed. */

static DWORD child_id;
static HANDLE event, copy;
static int failed = 21;

static const wchar_t *after_space(const wchar_t *text)
{
	int quoted = 0;
	for (; *text && (quoted || *text != L' '); ++text)
		if (*text == L'"')
			quoted = !quoted;
	while (*text == L' ')
		++text;
	return text;
}

static DWORD number(const wchar_t *text)
{
	DWORD value = 0;
	while (*text >= L'0' && *text <= L'9')
		value = value * 10 + (DWORD)(*text++ - L'0');
	return value;
}

static void append_number(wchar_t *text, DWORD value)
{
	wchar_t digits[12];
	int count = 0;
	do digits[count++] = (wchar_t)(L'0' + value % 10); while (value /= 10);
	while (*text)
		++text;
	*text++ = L' ';
	while (count)
		*text++ = digits[--count];
	*text = 0;
}

/* The parent's window: takes the child's handle to itself and hands the child the event through it. */
static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message != WM_APP)
		return DefWindowProcW(window, message, wparam, lparam);
	HANDLE given = NULL;
	copy = (HANDLE)lparam;
	if (GetProcessId(copy) != child_id)
		failed = 22;
	else if (!DuplicateHandle(GetCurrentProcess(), event, copy, &given, 0, FALSE, DUPLICATE_SAME_ACCESS) || !given)
		failed = 23;
	else
		failed = 0;
	return (LRESULT)given;
}

/* Starts this program again with the mode and the parent's id, answering the messages sent to the parent's window until it ends. */
static DWORD start(const wchar_t *mode, PROCESS_INFORMATION *started)
{
	wchar_t command[MAX_PATH + 32] = L"\"";
	GetModuleFileNameW(NULL, command + 1, MAX_PATH);
	lstrcatW(command, L"\" ");
	lstrcatW(command, mode);
	append_number(command, GetCurrentProcessId());
	STARTUPINFOW startup = {sizeof startup};
	DWORD code = 9;
	if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, started))
		return 7;
	child_id = started->dwProcessId;
	const DWORD began = GetTickCount();
	while (MsgWaitForMultipleObjects(1, &started->hProcess, FALSE, 30000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1 && GetTickCount() - began < 30000) {
		MSG message;
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
	}
	if (WaitForSingleObject(started->hProcess, 0) != WAIT_OBJECT_0 || !GetExitCodeProcess(started->hProcess, &code))
		code = 11;
	CloseHandle(started->hThread);
	CloseHandle(started->hProcess);
	return code;
}

/* The child: copies its pseudo handle into the parent as the mode says. */
static DWORD child(wchar_t mode, DWORD parent_id)
{
	HANDLE parent = OpenProcess(mode == L'd' ? SYNCHRONIZE : PROCESS_DUP_HANDLE, FALSE, parent_id), mine = NULL;
	if (!parent)
		return 0x80000000U | GetLastError();
	BOOL done;
	if (mode == L't')
		done = DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), parent, &mine, 0, FALSE, DUPLICATE_SAME_ACCESS);
	else
		done = DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), parent, &mine, PROCESS_DUP_HANDLE | SYNCHRONIZE |
			PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DUPLICATE_CLOSE_SOURCE);
	const DWORD error = GetLastError();
	CloseHandle(parent);
	if (!done)
		return 0x80000000U | error;
	if (mode != L'p')
		return (DWORD)(ULONG_PTR)mine;
	HWND window = FindWindowW(L"RavenSelfHandle", NULL);
	if (!window)
		return 0x80000000U | 1400;
	HANDLE given = (HANDLE)SendMessageW(window, WM_APP, 0, (LPARAM)mine);
	if (!given)
		return 0x80000000U | 6;
	return SetEvent(given) ? 0 : 0x80000000U | GetLastError();
}

int raven_entry(void)
{
	const wchar_t *words = after_space(GetCommandLineW());
	if ((words[0] == L'p' || words[0] == L't' || words[0] == L'd') && words[1] == L' ')
		return (int)child(words[0], number(words + 2));
	WNDCLASSW type = {0};
	type.lpfnWndProc = procedure;
	type.hInstance = GetModuleHandleW(NULL);
	type.lpszClassName = L"RavenSelfHandle";
	if (!RegisterClassW(&type) || !CreateWindowExW(0, L"RavenSelfHandle", L"", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, type.hInstance, NULL))
		return 13;
	event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!event)
		return 15;
	PROCESS_INFORMATION started;
	const DWORD code = start(L"p", &started);
	if (failed)
		return failed;
	if (code)
		return 24;
	if (WaitForSingleObject(event, 0) != WAIT_OBJECT_0)
		return 25;
	if (WaitForSingleObject(copy, 0) != WAIT_OBJECT_0)
		return 26;
	if (!CloseHandle(copy))
		return 27;
	const DWORD thread = start(L"t", &started);
	if (!thread || (thread & 0x80000000U) || thread % 4)
		return 30;
	HANDLE handle = (HANDLE)(ULONG_PTR)thread;
	if (GetThreadId(handle) != started.dwThreadId)
		return 31;
	if (WaitForSingleObject(handle, 0) != WAIT_OBJECT_0)
		return 32;
	if (!CloseHandle(handle))
		return 33;
	if (start(L"d", &started) != (0x80000000U | ERROR_ACCESS_DENIED))
		return 40;
	return 0;
}
