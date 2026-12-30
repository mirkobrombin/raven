/* On a monitor of 1280x720 pixels at 100% and one of 1400x700 at 175% to its right: a dialog made on the second one is as large in inches
   as one made on the first, with its control and its font, and follows when it moves. The exit code names the first check that failed. */
#define _WIN32_WINNT 0x0a00
#include <windows.h>

/* A dialog of 120x60 units in the 8 point shell font with a button of 50x14 at 20, 30. */
static WORD template[64];

static WORD *text(WORD *at, const WCHAR *string)
{
	while ((*at++ = *string++)) {}
	return at;
}

static void fill_template(void)
{
	DLGTEMPLATE *dialog = (DLGTEMPLATE *)template;
	DLGITEMTEMPLATE *item;
	WORD *at = (WORD *)(dialog + 1);
	dialog->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_SETFONT | DS_ABSALIGN;
	dialog->cdit = 1;
	dialog->cx = 120;
	dialog->cy = 60;
	/* No menu, the usual class. */
	at = text(text(text(at, L""), L""), L"scaled");
	*at++ = 8;
	at = text(at, L"MS Shell Dlg");
	item = (DLGITEMTEMPLATE *)(((ULONG_PTR)at + 3) & ~(ULONG_PTR)3);
	item->style = WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON;
	item->x = 20;
	item->y = 30;
	item->cx = 50;
	item->cy = 14;
	item->id = 7;
	at = (WORD *)(item + 1);
	*at++ = 0xffff;
	*at++ = 0x0080;
	text(at, L"OK");
}

static INT_PTR CALLBACK procedure(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	return message == WM_INITDIALOG;
}

typedef struct {
	RECT client, button;
	LONG height;
} measures;

static measures measure(HWND dialog)
{
	measures found;
	LOGFONTW face;
	const HWND button = GetDlgItem(dialog, 7);
	GetClientRect(dialog, &found.client);
	GetWindowRect(button, &found.button);
	MapWindowPoints(NULL, dialog, (POINT *)&found.button, 2);
	GetObjectW((HFONT)SendMessageW(button, WM_GETFONT, 0, 0), sizeof face, &face);
	found.height = face.lfHeight;
	return found;
}

static BOOL near_to(int value, int wanted, int slack) { return value >= wanted - slack && value <= wanted + slack; }

/* Whether one is the other times 1.75. The units of a font are whole pixels, which it grows by. */
static BOOL grown(const measures *large, const measures *small)
{
	return large->height == MulDiv(small->height, 168, 96) && near_to(large->client.right, MulDiv(small->client.right, 168, 96), 20) &&
		near_to(large->client.bottom, MulDiv(small->client.bottom, 168, 96), 20) &&
		near_to(large->button.left, MulDiv(small->button.left, 168, 96), 2) && near_to(large->button.bottom, MulDiv(small->button.bottom, 168, 96), 2);
}

int raven_entry(void)
{
	HWND dialog;
	measures small, large, moved;
	if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) || GetSystemMetrics(SM_CMONITORS) != 2)
		return 1;
	fill_template();
	dialog = CreateDialogIndirectParamW(GetModuleHandleW(NULL), (DLGTEMPLATE *)template, NULL, procedure, 0);
	if (!dialog || GetDpiForWindow(dialog) != 96)
		return 2;
	small = measure(dialog);
	SetWindowPos(dialog, NULL, 1400, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
	moved = measure(dialog);
	if (GetDpiForWindow(dialog) != 168 || !grown(&moved, &small))
		return 3;
	SetWindowPos(dialog, NULL, 100, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
	moved = measure(dialog);
	if (moved.height != small.height || !near_to(moved.client.right, small.client.right, 2) || !near_to(moved.button.right, small.button.right, 2))
		return 4;
	DestroyWindow(dialog);
	((DLGTEMPLATE *)template)->x = 1000;
	dialog = CreateDialogIndirectParamW(GetModuleHandleW(NULL), (DLGTEMPLATE *)template, NULL, procedure, 0);
	large = measure(dialog);
	if (!dialog || GetDpiForWindow(dialog) != 168 || !grown(&large, &small))
		return 5;
	return 0;
}
