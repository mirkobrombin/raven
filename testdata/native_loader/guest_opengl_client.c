/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* OpenGL in a child window, as the view of an editor is, and in a child of another process's window, as the panel of a plug-in is. The
 * program draws in a child of its own, then starts itself again with its window's handle; the second process draws there until the window
 * is gone, and the first finds the pixels in its own window. Returns the number of the first check that failed, those of the second
 * process above 100. */
#include <windows.h>
#include <GL/gl.h>

static const wchar_t outer_class[] = L"RavenOpenGLOuter", guest_class[] = L"RavenOpenGLGuest";
static HWND outer, guest;
static int blue;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_APP + 1)
		return blue = 1;
	return DefWindowProcW(window, message, wparam, lparam);
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	Sleep(2);
}

static HGLRC start_drawing(HDC dc)
{
	PIXELFORMATDESCRIPTOR format = {sizeof format, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
	const int chosen = ChoosePixelFormat(dc, &format);
	HGLRC drawing = chosen && SetPixelFormat(dc, chosen, &format) ? wglCreateContext(dc) : NULL;
	return drawing && wglMakeCurrent(dc, drawing) ? drawing : NULL;
}

/* The upper half in one colour and the lower half in red, with no alpha, which a window shows all the same. */
static void draw(int width, int height)
{
	glViewport(0, 0, width, height);
	glDisable(GL_SCISSOR_TEST);
	glClearColor(0, blue ? 0 : 1, blue ? 1 : 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	glEnable(GL_SCISSOR_TEST);
	glScissor(0, 0, width, height / 2);
	glClearColor(1, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
}

static int check_child(void)
{
	const HWND child = CreateWindowExW(0, guest_class, L"", WS_CHILD | WS_VISIBLE, 120, 10, 40, 30, outer, NULL, GetModuleHandleW(NULL), NULL);
	const HDC dc = GetDC(child);
	DWORD pixels[2] = {0};
	HGLRC drawing;
	if (!child || !(drawing = start_drawing(dc)))
		return 2;
	draw(40, 30);
	glReadPixels(39, 29, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixels[0]);
	glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixels[1]);
	if ((pixels[0] & 0xffffff) != 0x00ff00 || (pixels[1] & 0xffffff) != 0x0000ff || glGetError())
		return 3;
	wglMakeCurrent(NULL, NULL);
	wglDeleteContext(drawing);
	ReleaseDC(child, dc);
	return DestroyWindow(child) ? 0 : 4;
}

static int run_guest(HWND parent)
{
	int alignment = 0;
	HDC dc;
	guest = CreateWindowExW(0, guest_class, L"", WS_CHILD | WS_VISIBLE, 20, 10, 60, 40, parent, NULL, GetModuleHandleW(NULL), NULL);
	if (!guest)
		return 101;
	dc = GetDC(guest);
	if (!start_drawing(dc))
		return 102;
	glPixelStorei(GL_PACK_ALIGNMENT, 8);
	while (IsWindow(guest)) {
		RECT client;
		if (!GetClientRect(guest, &client))
			break;
		draw(client.right, client.bottom);
		if (!SwapBuffers(dc) && IsWindow(guest))
			return 103;
		glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
		if (alignment != 8 || glGetError())
			return 104;
		pump();
	}
	return 0;
}

static int wait_color(int x, int y, COLORREF wanted)
{
	COLORREF pixel = CLR_INVALID;
	int rounds;
	for (rounds = 0; rounds < 6000 && pixel != wanted; ++rounds) {
		const HDC dc = GetDC(outer);
		pump();
		pixel = GetPixel(dc, x, y);
		ReleaseDC(outer, dc);
	}
	return pixel == wanted;
}

static int run_outer(HANDLE process)
{
	HWND inside;
	int rounds;
	if (!wait_color(50, 15, RGB(0, 255, 0)) || !wait_color(50, 45, RGB(255, 0, 0)))
		return 10;
	if (!wait_color(19, 30, RGB(255, 255, 255)) || !wait_color(81, 30, RGB(255, 255, 255)))
		return 11;
	if (!(inside = FindWindowExW(outer, NULL, guest_class, NULL)) || !SendMessageW(inside, WM_APP + 1, 0, 0) || !wait_color(50, 15, RGB(0, 0, 255)))
		return 12;
	if (!MoveWindow(inside, 20, 10, 100, 40, TRUE) || !wait_color(110, 15, RGB(0, 0, 255)) || !wait_color(110, 45, RGB(255, 0, 0)))
		return 13;
	DestroyWindow(outer);
	for (rounds = 0; rounds < 3000 && WaitForSingleObject(process, 0) != WAIT_OBJECT_0; ++rounds)
		pump();
	return WaitForSingleObject(process, 0) == WAIT_OBJECT_0 ? 0 : 14;
}

int raven_entry(void)
{
	const wchar_t *line = GetCommandLineW();
	wchar_t path[MAX_PATH], command[MAX_PATH + 64];
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION information;
	WNDCLASSW definition = {0};
	DWORD code = 0;
	int failed;
	definition.lpfnWndProc = procedure;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpszClassName = guest_class;
	RegisterClassW(&definition);
	for (; *line; ++line)
		if (line[0] == L'/' && line[1] == L'g' && line[2] == L':') {
			ULONG_PTR parent = 0;
			for (line += 3; *line >= L'0' && *line <= L'9'; ++line)
				parent = parent * 10 + (ULONG_PTR)(*line - L'0');
			return run_guest((HWND)parent);
		}
	definition.lpszClassName = outer_class;
	definition.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
	RegisterClassW(&definition);
	outer = CreateWindowExW(0, outer_class, L"Outer", WS_POPUP | WS_VISIBLE, 60, 60, 200, 100, NULL, NULL, definition.hInstance, NULL);
	if (!outer || !GetModuleFileNameW(NULL, path, MAX_PATH))
		return 1;
	UpdateWindow(outer);
	if ((failed = check_child()))
		return failed;
	wsprintfW(command, L"\"%s\" /g:%lu", path, (DWORD)(ULONG_PTR)outer);
	if (!CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &information))
		return 5;
	failed = run_outer(information.hProcess);
	if (GetExitCodeProcess(information.hProcess, &code) && code && code != STILL_ACTIVE)
		return (int)code;
	/* What is left of it would hold the runtime's output open. */
	if (failed)
		TerminateProcess(information.hProcess, 1);
	return failed;
}
