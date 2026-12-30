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
