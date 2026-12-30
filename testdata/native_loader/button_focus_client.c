// The focus rectangle of a check box lies around its text, wherever the style puts the text: at the top, in the middle or at the bottom,
// on one line or on several. Returns 0, or the number of the style and of the check that failed.
#include <windows.h>

enum { width = 180, height = 60, text_from = 20 };

static COLORREF plain[width * height];

/* What differs from the empty corner of the control, or with `focused` from the picture without the focus. */
static RECT marked(HDC dc, BOOL focused)
{
	RECT found = {width, height, 0, 0};
	const COLORREF empty = GetPixel(dc, width - 1, height / 2);
	for (int y = 0; y < height; ++y)
		for (int x = text_from; x < width; ++x) {
			const COLORREF pixel = GetPixel(dc, x, y);
			if (pixel != (focused ? plain[y * width + x] : empty)) {
				found.left = min(found.left, x);
				found.top = min(found.top, y);
				found.right = max(found.right, x + 1);
				found.bottom = max(found.bottom, y + 1);
			}
			if (!focused)
				plain[y * width + x] = pixel;
		}
	return found;
}

static int check_style(HWND window, HDC dc, DWORD style)
{
	const HWND button = CreateWindowExW(0, L"BUTTON", L"Accept the terms", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | style, 0, 0, width, height,
		window, (HMENU)1, GetModuleHandleW(NULL), NULL);
	if (!button)
		return 1;
	SendMessageW(button, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT | PRF_ERASEBKGND);
	const RECT text = marked(dc, FALSE);
	SendMessageW(button, WM_UPDATEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
	SendMessageW(button, WM_SETFOCUS, 0, 0);
	SendMessageW(button, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT | PRF_ERASEBKGND);
	const RECT focus = marked(dc, TRUE);
	DestroyWindow(button);
	if (IsRectEmpty(&text) || IsRectEmpty(&focus))
		return 2;
	if (focus.top > text.top || focus.bottom < text.bottom || focus.right < text.right)
		return 3;
	return text.top - focus.top > 8 || focus.bottom - text.bottom > 8 || focus.right - text.right > 8 ? 4 : 0;
}

int raven_entry(void)
{
	static const DWORD styles[] = {0, BS_TOP, BS_BOTTOM, BS_VCENTER, BS_MULTILINE, BS_MULTILINE | BS_TOP, BS_MULTILINE | BS_BOTTOM};
	WNDCLASSW definition = {0};
	definition.lpfnWndProc = DefWindowProcW;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpszClassName = L"raven.button.focus";
	RegisterClassW(&definition);
	const HWND window = CreateWindowExW(0, definition.lpszClassName, L"", WS_POPUP, 0, 0, 200, 80, NULL, NULL, definition.hInstance, NULL);
	const HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
	SelectObject(dc, CreateCompatibleBitmap(screen, width, height));
	if (!window)
		return 1;
	for (int index = 0; index < (int)ARRAYSIZE(styles); ++index) {
		const int failed = check_style(window, dc, styles[index]);
		if (failed)
			return (index + 1) * 10 + failed;
	}
	return 0;
}
