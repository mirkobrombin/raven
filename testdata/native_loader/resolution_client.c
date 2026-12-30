/* A program that is aware of the scale on a monitor of 1400x700 pixels at 175%. Until it says so it draws for 800x400 pixels at 96 dots
   per inch, or for all of them on a desktop that enlarges nothing (WHOLE_SCREEN). The exit code names the first check that failed. */
#define _WIN32_WINNT 0x0a00
#include <windows.h>

#ifdef WHOLE_SCREEN
enum { PLAIN_WIDTH = 1400, PLAIN_HEIGHT = 700 };
#else
enum { PLAIN_WIDTH = 800, PLAIN_HEIGHT = 400 };
#endif

static BOOL frame_is(HWND window, DWORD style)
{
	RECT outer, inner, wanted, other;
	POINT corner = {0, 0};
	GetWindowRect(window, &outer);
	GetClientRect(window, &inner);
	ClientToScreen(window, &corner);
	OffsetRect(&inner, corner.x, corner.y);
	wanted = other = inner;
	return AdjustWindowRectEx(&wanted, style, TRUE, 0) && EqualRect(&wanted, &outer) && AdjustWindowRectExForDpi(&other, style, TRUE, 0, 168) &&
		EqualRect(&other, &outer);
}

int raven_entry(void)
{
	static NONCLIENTMETRICSW sizes, plain;
	static TEXTMETRICW text;
	static WNDCLASSW type;
	const HDC screen = GetDC(NULL);
	const int height = GetSystemMetrics(SM_CYSCREEN), caption = GetSystemMetrics(SM_CYCAPTION);
	HWND window;
	HMENU menu;
	RECT part;
	if (GetSystemMetrics(SM_CXSCREEN) != PLAIN_WIDTH || height != PLAIN_HEIGHT || GetDpiForSystem() != 96 || GetDeviceCaps(screen, LOGPIXELSX) != 96 || caption != 26)
		return 1;
	if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE))
		return 2;
	if (GetSystemMetrics(SM_CXSCREEN) != 1400 || GetSystemMetrics(SM_CYSCREEN) != 700 || GetDeviceCaps(screen, HORZRES) != 1400)
		return 3;
	if (GetDpiForSystem() != 168 || GetDeviceCaps(screen, LOGPIXELSX) != 168 || GetDeviceCaps(screen, LOGPIXELSY) != 168)
		return 4;
	if (GetDpiFromDpiAwarenessContext(GetThreadDpiAwarenessContext()) != 168 ||
		GetDpiFromDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE) != 168)
		return 5;
	/* A caption of 26, a menu bar of 19 and an icon of 32 at 96 dots per inch. */
	if (GetSystemMetrics(SM_CYCAPTION) != 46 || GetSystemMetrics(SM_CYMENU) != 33 || GetSystemMetrics(SM_CXICON) != 56 ||
		GetSystemMetrics(SM_CXVSCROLL) != GetSystemMetricsForDpi(SM_CXVSCROLL, 168) || GetSystemMetricsForDpi(SM_CYCAPTION, 96) != 26)
		return 6;
	sizes.cbSize = plain.cbSize = sizeof sizes;
	if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof sizes, &sizes, 0) ||
		!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof plain, &plain, 0, 96) ||
		sizes.lfMessageFont.lfHeight != MulDiv(plain.lfMessageFont.lfHeight, 168, 96) || sizes.iScrollWidth != GetSystemMetrics(SM_CXVSCROLL))
		return 7;
	if (!GetTextMetricsW(screen, &text) || text.tmDigitizedAspectX != 168)
		return 8;
	type.lpfnWndProc = DefWindowProcW;
	type.lpszClassName = L"Scaled";
	RegisterClassW(&type);
	menu = CreateMenu();
	AppendMenuW(menu, MF_STRING, 7, L"&File");
	window = CreateWindowExW(0, L"Scaled", L"scaled", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 80, 700, 420, NULL, menu, NULL, NULL);
	if (!window || GetDpiForWindow(window) != 168)
		return 9;
	if (!frame_is(window, WS_OVERLAPPEDWINDOW))
		return 10;
	/* The menu's text is of the larger font: its item is wider than one at 96 dots per inch can be. */
	if (!GetMenuItemRect(window, menu, 0, &part) || part.bottom - part.top != 33 || part.right - part.left < 50)
		return 11;
	/* The system aware context of another resolution is not for this system. */
	if (SetThreadDpiAwarenessContext((DPI_AWARENESS_CONTEXT)0x6011) || !SetThreadDpiAwarenessContext((DPI_AWARENESS_CONTEXT)0xa811) ||
		GetDpiFromDpiAwarenessContext(GetThreadDpiAwarenessContext()) != 168)
		return 12;
	return 0;
}
