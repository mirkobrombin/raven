/* A program that sizes and draws the menu bar of its window through the messages of the visual styles: the bar is as high as it asks for,
 * and shows what it draws. The structures are those of the UAHMenuBar sample of win32-custom-menubar-aero-theme. The exit code names the
 * first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define DRAW_BAR 0x91
#define DRAW_ITEM 0x92
#define MEASURE_ITEM 0x94
#define BAR_COLOR RGB(10, 60, 20)
#define FILE_COLOR RGB(200, 30, 40)

struct bar {
	HMENU menu;
	HDC dc;
	DWORD flags;
};
struct item {
	int position;
	DWORD sizes[13];
};
struct drawing {
	DRAWITEMSTRUCT draw;
	struct bar bar;
	struct item item;
};
struct measuring {
	MEASUREITEMSTRUCT measure;
	struct bar bar;
	struct item item;
};

static HMENU menu;
static int measured, odd;
static UINT offered;

static void fill(HDC dc, const RECT *rect, COLORREF color)
{
	const HBRUSH brush = CreateSolidBrush(color);
	FillRect(dc, rect, brush);
	DeleteObject(brush);
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == MEASURE_ITEM) {
		struct measuring *asked = (struct measuring *)lparam;
		const LRESULT result = DefWindowProcW(window, message, wparam, lparam);
		odd |= asked->bar.menu != menu || asked->measure.CtlType != ODT_MENU || asked->item.position > 1;
		measured |= 1 << asked->item.position;
		offered = asked->measure.itemHeight;
		asked->measure.itemHeight += 6;
		if (!asked->item.position)
			asked->measure.itemWidth = 70;
		return result;
	}
	if (message == DRAW_BAR) {
		const struct bar *bar = (const struct bar *)lparam;
		MENUBARINFO info = {sizeof(info)};
		RECT outer;
		GetMenuBarInfo(window, OBJID_MENU, 0, &info);
		GetWindowRect(window, &outer);
		OffsetRect(&info.rcBar, -outer.left, -outer.top);
		fill(bar->dc, &info.rcBar, BAR_COLOR);
		odd |= bar->menu != menu;
		return TRUE;
	}
	if (message == DRAW_ITEM) {
		const struct drawing *asked = (const struct drawing *)lparam;
		/* The second item is left to the default procedure, which writes it over the bar. */
		if (asked->item.position)
			return DefWindowProcW(window, message, wparam, lparam);
		odd |= asked->draw.itemState & (ODS_SELECTED | ODS_GRAYED);
		fill(asked->bar.dc, &asked->draw.rcItem, FILE_COLOR);
		return TRUE;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static HWND make(const WCHAR *name, WNDPROC handler, HMENU bar)
{
	static const WNDCLASSW blank;
	WNDCLASSW definition = blank;
	definition.lpfnWndProc = handler;
	definition.lpszClassName = name;
	return RegisterClassW(&definition) ?
		CreateWindowExW(0, name, name, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 320, 200, NULL, bar, NULL, NULL) : NULL;
}

static int client_top(HWND window)
{
	POINT corner = {0, 0};
	RECT outer;
	ClientToScreen(window, &corner);
	GetWindowRect(window, &outer);
	return corner.y - outer.top;
}

static HMENU make_bar(void)
{
	const HMENU bar = CreateMenu();
	AppendMenuW(bar, MF_POPUP, (UINT_PTR)CreatePopupMenu(), L"&File");
	AppendMenuW(bar, MF_POPUP, (UINT_PTR)CreatePopupMenu(), L"&Edit");
	return bar;
}

int raven_entry(void)
{
	HWND plain, window;
	RECT first, second, outer;
	MSG message;
	HDC dc;
	int written = 0;

	plain = make(L"raven.menu.plain", DefWindowProcW, make_bar());
	menu = make_bar();
	window = make(L"raven.menu.bar", procedure, menu);
	if (!plain || !window)
		return 1;
	UpdateWindow(window);
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
	if (measured != 3 || !offered)
		return 10;
	if (client_top(window) != client_top(plain) + 6)
		return 11;
	if (!GetMenuItemRect(window, menu, 0, &first) || !GetMenuItemRect(window, menu, 1, &second))
		return 12;
	if (first.right - first.left != 70 || second.left != first.right || first.bottom - first.top != (int)offered + 6)
		return 13;
	GetWindowRect(window, &outer);
	OffsetRect(&first, -outer.left, -outer.top);
	OffsetRect(&second, -outer.left, -outer.top);
	dc = GetWindowDC(window);
	if (GetPixel(dc, first.left + 2, first.top + 2) != FILE_COLOR || GetPixel(dc, first.right - 2, first.bottom - 2) != FILE_COLOR)
		return 14;
	if (GetPixel(dc, second.right + 20, second.top + 5) != BAR_COLOR || GetPixel(dc, second.left + 1, second.top + 1) != BAR_COLOR)
		return 15;
	for (int y = second.top; y < second.bottom; ++y)
		for (int x = second.left; x < second.right; ++x)
			written += GetPixel(dc, x, y) != BAR_COLOR;
	ReleaseDC(window, dc);
	if (written < 10)
		return 16;
	/* A longer name makes the program size the bar again. */
	measured = 0;
	ModifyMenuW(menu, 1, MF_BYPOSITION | MF_STRING, 7, L"A longer name");
	DrawMenuBar(window);
	if (measured != 3 || !GetMenuItemRect(window, menu, 1, &first) || first.right - first.left <= second.right - second.left)
		return 17;
	return odd ? 18 : 0;
}
