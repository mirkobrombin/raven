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
