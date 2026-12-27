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

/* The same shapes for a bitmap and for a window; the names of the figures begin with the place drawn to. */
static void draw(const char *place, HDC target, HDC picture)
{
	static const wchar_t text[] = L"The quick brown fox jumps over the lazy dog";
	char name[48];
	HBRUSH brushes[2] = {CreateSolidBrush(RGB(200, 40, 40)), CreateSolidBrush(RGB(40, 40, 200))};
	LONGLONG start = bench_now();
	for (int index = 0; index < DRAWN; ++index) {
		const RECT area = {index % 500, index % 380, index % 500 + 100, index % 380 + 80};
		bench_check("fill", FillRect(target, &area, brushes[index & 1]));
	}
	GdiFlush();
	wsprintfA(name, "%s_fill", place);
	bench_report(name, start, DRAWN);

	start = bench_now();
	for (int index = 0; index < DRAWN; ++index)
		bench_check("line", MoveToEx(target, index % WIDE, 0, NULL) && LineTo(target, WIDE - index % WIDE, HIGH));
	GdiFlush();
	wsprintfA(name, "%s_line", place);
	bench_report(name, start, DRAWN);

	start = bench_now();
	for (int index = 0; index < DRAWN; ++index)
		bench_check("copy", BitBlt(target, index % 500, index % 340, 128, 128, picture, 0, 0, SRCCOPY));
	GdiFlush();
	wsprintfA(name, "%s_copy", place);
	bench_report(name, start, DRAWN);

	SetBkMode(target, TRANSPARENT);
	start = bench_now();
	for (int index = 0; index < DRAWN; ++index)
		bench_check("text", TextOutW(target, index % 200, index % 440, text, ARRAYSIZE(text) - 1));
	GdiFlush();
	wsprintfA(name, "%s_text", place);
	bench_report(name, start, DRAWN);
	DeleteObject(brushes[0]);
	DeleteObject(brushes[1]);
}

void __stdcall entry(void)
{
	instance = GetModuleHandleW(NULL);
	const WNDCLASSW class_info = {CS_OWNDC, procedure, 0, 0, instance, NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
		(HBRUSH)(COLOR_WINDOW + 1), NULL, L"RavenBench"};
	bench_check("class", RegisterClassW(&class_info));
	HWND window = CreateWindowExW(0, L"RavenBench", L"Desktop benchmark", WS_OVERLAPPEDWINDOW, 50, 50, WIDE, HIGH, NULL, NULL, instance, NULL);
	bench_check("window", window != NULL);
	ShowWindow(window, SW_SHOW);
	UpdateWindow(window);
	pump();
	messages(window);

	HDC screen = GetDC(window);
	HDC picture = CreateCompatibleDC(screen), memory = CreateCompatibleDC(screen);
	bench_check("bitmaps", SelectObject(picture, CreateCompatibleBitmap(screen, 128, 128)) &&
		SelectObject(memory, CreateCompatibleBitmap(screen, WIDE, HIGH)));
	bench_check("picture", PatBlt(picture, 0, 0, 128, 128, WHITENESS));
	draw("bitmap", memory, picture);
	draw("window", screen, picture);
	bench_done();
}
