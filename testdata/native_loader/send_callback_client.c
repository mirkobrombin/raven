#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// SendMessageCallbackW as Microsoft documents it: a window of the calling thread answers at once and the callback runs right after its
// procedure; a window of another thread answers in that thread, the call returns without waiting, and the callback runs on the caller
// when it next looks at its messages. With no callback and 1 as its data the message waits as a sent one even for a window of the
// calling thread, as Windows does it, until the thread next looks at its messages. The exit code names the first check that failed.

static HWND mine, theirs;
static HANDLE ready;
static volatile LONG calls;
static ULONG_PTR seen_data;
static LRESULT seen_result;
static DWORD seen_thread;
static LONG answers;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_APP) {
		++answers;
		return (LRESULT)wparam + lparam;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static void CALLBACK answered(HWND window, UINT message, ULONG_PTR data, LRESULT result)
{
	if (message == WM_APP && (window == mine || window == theirs)) {
		seen_data = data;
		seen_result = result;
		seen_thread = GetCurrentThreadId();
		InterlockedIncrement(&calls);
	}
}

static DWORD WINAPI other_thread(void *instance)
{
	theirs = CreateWindowExW(0, L"raven.send.callback", L"theirs", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, instance, NULL);
	SetEvent(ready);
	MSG message;
	while (GetMessageW(&message, NULL, 0, 0) > 0)
		DispatchMessageW(&message);
	return 0;
}

int raven_entry(void)
{
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSW type = {0, procedure, 0, 0, instance, NULL, NULL, NULL, NULL, L"raven.send.callback"};
	if (!RegisterClassW(&type))
		return 1;
	mine = CreateWindowExW(0, L"raven.send.callback", L"mine", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, instance, NULL);
	if (!mine)
		return 2;
	if (!SendMessageCallbackW(mine, WM_APP, 40, 2, answered, 7) || calls != 1 || seen_data != 7 || seen_result != 42 ||
		seen_thread != GetCurrentThreadId())
		return 3;
	// No callback: 0 and 2 as data answer at once, 1 leaves the message waiting as a sent one.
	answers = 0;
	if (!SendMessageCallbackW(mine, WM_APP, 1, 1, NULL, 0) || answers != 1 || !SendMessageCallbackW(mine, WM_APP, 1, 1, NULL, 2) || answers != 2)
		return 10;
	if (!SendMessageCallbackW(mine, WM_APP, 1, 1, NULL, 1) || answers != 2)
		return 11;
	const DWORD status = GetQueueStatus(QS_ALLINPUT);
	if (!(HIWORD(status) & QS_SENDMESSAGE) || !(LOWORD(status) & QS_SENDMESSAGE))
		return 12;
	MSG waiting;
	PeekMessageW(&waiting, NULL, 0, 0, PM_NOREMOVE);
	if (answers != 3 || calls != 1)
		return 13;
	ready = CreateEventW(NULL, TRUE, FALSE, NULL);
	HANDLE thread = CreateThread(NULL, 0, other_thread, instance, 0, NULL);
	if (!thread || WaitForSingleObject(ready, 10000) != WAIT_OBJECT_0 || !theirs)
		return 4;
	if (!SendMessageCallbackW(theirs, WM_APP, 50, 5, answered, 9))
		return 5;
	// The answer waits until this thread looks at its messages.
	Sleep(300);
	if (calls != 1)
		return 6;
	MSG message;
	for (ULONGLONG deadline = GetTickCount64() + 10000; calls == 1 && GetTickCount64() < deadline;) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		Sleep(10);
	}
	if (calls != 2 || seen_data != 9 || seen_result != 55 || seen_thread != GetCurrentThreadId())
		return 7;
	if (SendMessageCallbackW((HWND)(ULONG_PTR)0x1234, WM_APP, 0, 0, answered, 0) || GetLastError() != ERROR_INVALID_WINDOW_HANDLE)
		return 8;
	PostMessageW(theirs, WM_QUIT, 0, 0);
	return WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0 ? 0 : 9;
}
