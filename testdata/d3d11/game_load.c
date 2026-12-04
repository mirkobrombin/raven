/* Direct3D 11 workload shaped like a game's frame, for measuring the frame rate in seconds instead of starting a real game. Each frame
 * a pool of worker threads is woken with a semaphore and reports back with another, as a job system does; the render thread polls the
 * keyboard with GetAsyncKeyState, then draws DRAWS textured quads, each with a constant buffer mapped with WRITE_DISCARD, a texture out
 * of TEXTURES and a viewport of its own, and presents without waiting for the display. After WARM frames the program times FRAMES
 * frames with the performance counter and writes "frames microseconds draws workers" to C:\game_load.txt; a failure writes
 * "FAIL step hresult" there and exits with 1. */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include "tex_shaders.h"

#define WIDE 1280
#define HIGH 720
#define WARM 60
#define FRAMES 600
#define DRAWS 400
#define TEXTURES 8
#define WORKERS 6
#define COLUMNS 20

struct vertex { float x, y, z; float u, v; };

static HANDLE start_work, work_done;
static volatile LONG stopping;
static volatile LONG checksum;

static void write_text(const wchar_t *path, const char *text)
{
	HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD n;
	WriteFile(f, text, lstrlenA(text), &n, NULL);
	CloseHandle(f);
}

static void fail(const char *step, HRESULT hr)
{
	char text[96];
	wsprintfA(text, "FAIL %s %08lx", step, (unsigned long)hr);
	write_text(L"C:\\game_load.txt", text);
	ExitProcess(1);
}

#define CHECK(step, call) do { HRESULT checked = (call); if (FAILED(checked)) fail(step, checked); } while (0)

/* A worker waits for the frame's start, does a little arithmetic as a job would, and reports that it is done. */
static DWORD WINAPI worker(void *parameter)
{
	unsigned seed = (unsigned)(ULONG_PTR)parameter;
	for (;;) {
		WaitForSingleObject(start_work, INFINITE);
		if (stopping)
			return 0;
		for (int round = 0; round < 2000; ++round)
			seed = seed * 1103515245u + 12345u;
		InterlockedAdd(&checksum, (LONG)(seed >> 16));
		ReleaseSemaphore(work_done, 1, NULL);
	}
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_DESTROY) {
		PostQuitMessage(0);
		return 0;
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

void __stdcall entry(void)
{
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW class_info = {sizeof class_info, 0, procedure, 0, 0, instance, NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, L"RavenGameLoad", NULL};
	RegisterClassExW(&class_info);
	RECT frame = {0, 0, WIDE, HIGH};
	AdjustWindowRect(&frame, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
	HWND window = CreateWindowExW(0, L"RavenGameLoad", L"Direct3D 11 game load", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0,
		frame.right - frame.left, frame.bottom - frame.top, NULL, NULL, instance, NULL);
	if (!window)
		fail("window", 0);
	ShowWindow(window, SW_SHOW);
	UpdateWindow(window);
	pump();

