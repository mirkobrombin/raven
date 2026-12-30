/* The keyboard layouts of the desktop as a program learns of them: the host gives it a keyboard with an Italian and a US layout, then
 * switches from the first to the second. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define ITALIAN 0x04100410
#define ENGLISH 0x04090409

static LONG_PTR changes[4];
static int count;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_INPUTLANGCHANGE && count < 4)
		changes[count++] = lparam;
	return DefWindowProcW(window, message, wparam, lparam);
}

/* Reads messages until the window was told of so many changes. */
static int told(int wanted)
{
	const ULONGLONG limit = GetTickCount64() + 8000;
	MSG message;
	while (count < wanted) {
		if (GetTickCount64() > limit)
			return 0;
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		Sleep(5);
	}
	return 1;
}

int raven_entry(void)
{
	static WNDCLASSW definition;
	HKL layouts[4] = {0};
	WCHAR name[KL_NAMELENGTH];
	HWND window;

	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"raven.keyboard.layout";
	if (!RegisterClassW(&definition))
		return 1;
	window = CreateWindowExW(0, definition.lpszClassName, L"layouts: ready", WS_POPUP | WS_VISIBLE, 0, 0, 64, 48, NULL, NULL, NULL, NULL);
	if (!window)
		return 2;
	if (!told(1) || changes[0] != ITALIAN)
		return 10;
	if ((LONG_PTR)GetKeyboardLayout(0) != ITALIAN || !GetKeyboardLayoutNameW(name) || lstrcmpW(name, L"00000410"))
		return 11;
	if (GetKeyboardLayoutList(0, NULL) != 2 || GetKeyboardLayoutList(4, layouts) != 2)
		return 12;
	if ((LONG_PTR)layouts[0] != ITALIAN || (LONG_PTR)layouts[1] != ENGLISH || layouts[2])
		return 13;
	if ((LONG_PTR)LoadKeyboardLayoutW(L"00000409", 0) != ENGLISH || (LONG_PTR)ActivateKeyboardLayout(layouts[0], 0) != ITALIAN)
		return 14;
	SetWindowTextW(window, L"layouts: next");
	InvalidateRect(window, NULL, TRUE);
	UpdateWindow(window);
	if (!told(2) || changes[1] != ENGLISH)
		return 20;
	if ((LONG_PTR)GetKeyboardLayout(0) != ENGLISH || !GetKeyboardLayoutNameW(name) || lstrcmpW(name, L"00000409"))
		return 21;
	return 0;
}
