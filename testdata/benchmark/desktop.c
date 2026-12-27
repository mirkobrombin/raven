#include "bench.h"

/* What a program's work with windows costs: messages sent within a thread, posted and sent to another thread, windows made and destroyed,
 * and shapes, lines, pictures and text drawn into a bitmap and into a window on the screen. */

#define WIDE 640
#define HIGH 480
#define SENT 200000
#define POSTED 100000
#define CROSSED 20000
#define WINDOWS 2000
#define DRAWN 20000

static HINSTANCE instance;
static HANDLE ready;
static HWND other;
static LONG received;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_USER) {
		++received;
		return (LRESULT)wparam + 1;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
}

static DWORD WINAPI answering(void *parameter)
{
	MSG message;
	(void)parameter;
	other = CreateWindowExW(0, L"RavenBench", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, instance, NULL);
	SetEvent(ready);
	while (GetMessageW(&message, NULL, 0, 0) > 0)
		DispatchMessageW(&message);
	return 0;
}

static void messages(HWND window)
{
	LONGLONG start = bench_now();
	for (unsigned index = 0; index < SENT; ++index)
		bench_check("send", SendMessageW(window, WM_USER, index, 0) == (LRESULT)index + 1);
	bench_report("message_send", start, SENT);

	received = 0;
	start = bench_now();
	/* A queue holds 10,000 messages, so they go in portions. */
	for (unsigned index = 0; index < POSTED; ++index) {
		bench_check("post", PostMessageW(window, WM_USER, index, 0));
		if (index % 1000 == 999)
			pump();
	}
	pump();
	bench_check("posted messages", received == POSTED);
	bench_report("message_post", start, POSTED);

	ready = CreateEventW(NULL, FALSE, FALSE, NULL);
	HANDLE thread = CreateThread(NULL, 0, answering, NULL, 0, NULL);
	bench_check("thread", thread && WaitForSingleObject(ready, INFINITE) == WAIT_OBJECT_0 && other);
	start = bench_now();
	for (unsigned index = 0; index < CROSSED; ++index)
		bench_check("send across", SendMessageW(other, WM_USER, index, 0) == (LRESULT)index + 1);
	bench_report("message_send_thread", start, CROSSED);

	start = bench_now();
	for (unsigned index = 0; index < WINDOWS; ++index) {
		HWND child = CreateWindowExW(0, L"BUTTON", L"Bench", WS_CHILD | WS_VISIBLE, 10, 10, 80, 24, window, NULL, instance, NULL);
		bench_check("child window", child && DestroyWindow(child));
	}
	bench_report("window_create", start, WINDOWS);
}

