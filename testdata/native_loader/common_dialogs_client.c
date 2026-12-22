/* The color, font, find and replace dialogs of comdlg32.dll, driven by their hooks and by the messages a person's typing sends: what they
   show at the start, what they give back, and the errors they name. The exit code names the first check that failed. */
#include <windows.h>
#include <commdlg.h>
#include <cderr.h>
#include <dlgs.h>
#include <colordlg.h>

static COLORREF custom[16];
static UINT find_message;
static DWORD told;
static BOOL hooked;

static UINT_PTR CALLBACK color_hook(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message != WM_INITDIALOG)
		return 0;
	hooked = ((CHOOSECOLORW *)lparam)->lCustData == 77 && GetDlgItemInt(dialog, COLOR_HUE, NULL, FALSE) == 0 &&
		GetDlgItemInt(dialog, COLOR_SAT, NULL, FALSE) == 240 && GetDlgItemInt(dialog, COLOR_LUM, NULL, FALSE) == 120;
	SetDlgItemInt(dialog, COLOR_RED, 0, FALSE);
	SetDlgItemInt(dialog, COLOR_BLUE, 255, FALSE);
	hooked = hooked && GetDlgItemInt(dialog, COLOR_HUE, NULL, FALSE) == 160;
	SendMessageW(dialog, WM_COMMAND, COLOR_ADD, 0);
	PostMessageW(dialog, WM_COMMAND, IDOK, 0);
	return 1;
}

static UINT_PTR CALLBACK font_hook(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message != WM_INITDIALOG)
		return 0;
	WCHAR size[8];
	GetDlgItemTextW(dialog, cmb3, size, 8);
	hooked = SendDlgItemMessageW(dialog, cmb1, CB_GETCOUNT, 0, 0) > 0 && SendDlgItemMessageW(dialog, cmb2, CB_GETCOUNT, 0, 0) > 0 &&
		size[0] == L'1' && size[1] == L'2' && !size[2];
	SetDlgItemTextW(dialog, cmb3, L"20");
	SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(cmb3, CBN_EDITCHANGE), (LPARAM)GetDlgItem(dialog, cmb3));
	PostMessageW(dialog, WM_COMMAND, IDOK, 0);
	return 1;
}

static LRESULT CALLBACK owner_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == find_message)
		told = ((const FINDREPLACEW *)lparam)->Flags;
	return DefWindowProcW(window, message, wparam, lparam);
}

static int check_find(HWND owner)
{
	WCHAR what[32] = L"needle", with[32] = L"thread";
	char narrow[32] = "needle";
	FINDREPLACEW request = {sizeof request, owner, NULL, FR_DOWN | FR_MATCHCASE | FR_NOWHOLEWORD, what, with, 32, 32};
	FINDREPLACEA ansi = {sizeof ansi, owner, NULL, 0, narrow, NULL, 32, 0};
	HWND dialog = FindTextW(&request);
	if (!dialog || !IsWindowVisible(dialog) || IsWindowEnabled(GetDlgItem(dialog, chx1)) || IsDlgButtonChecked(dialog, rad2) != BST_CHECKED)
		return 20;
	SetDlgItemTextW(dialog, edt1, L"");
	if (IsWindowEnabled(GetDlgItem(dialog, IDOK)))
		return 21;
	SetDlgItemTextW(dialog, edt1, L"pin");
	SendMessageW(dialog, WM_COMMAND, IDOK, 0);
	if ((told & (FR_FINDNEXT | FR_DOWN | FR_MATCHCASE | FR_WHOLEWORD)) != (FR_FINDNEXT | FR_DOWN | FR_MATCHCASE) || lstrcmpW(what, L"pin"))
		return 22;
	SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
	if (!(told & FR_DIALOGTERM) || IsWindow(dialog))
		return 23;
	dialog = ReplaceTextW(&request);
	if (!dialog)
		return 24;
	SetDlgItemTextW(dialog, edt2, L"rope");
	SendMessageW(dialog, WM_COMMAND, psh2, 0);
	if (!(told & FR_REPLACEALL) || lstrcmpW(with, L"rope"))
		return 25;
	SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
	dialog = FindTextA(&ansi);
	if (!dialog)
		return 26;
	SetDlgItemTextW(dialog, edt1, L"nail");
	SendMessageW(dialog, WM_COMMAND, IDOK, 0);
	if (lstrcmpA(narrow, "nail"))
		return 27;
	SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
	request.wFindWhatLen = 0;
	return FindTextW(&request) || CommDlgExtendedError() != FRERR_BUFFERLENGTHZERO ? 28 : 0;
}

int raven_entry(void)
{
	WNDCLASSW kind = {0, owner_proc, 0, 0, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"CommonDialogOwner"};
	find_message = RegisterWindowMessageW(FINDMSGSTRINGW);
	RegisterClassW(&kind);
	const HWND owner = CreateWindowW(L"CommonDialogOwner", L"Owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 200, NULL, NULL, NULL, NULL);
	CHOOSECOLORW color = {sizeof color, owner, NULL, RGB(255, 0, 0), custom, CC_RGBINIT | CC_FULLOPEN | CC_ENABLEHOOK, 77, color_hook};
	if (!ChooseColorW(&color) || !hooked)
		return 1;
	if (color.rgbResult != RGB(0, 0, 255) || custom[0] != RGB(0, 0, 255) || CommDlgExtendedError())
		return 2;
	color.lStructSize = 4;
	if (ChooseColorW(&color) || CommDlgExtendedError() != CDERR_STRUCTSIZE)
		return 3;
	color.lStructSize = sizeof color;
	color.lpfnHook = NULL;
	if (ChooseColorW(&color) || CommDlgExtendedError() != CDERR_NOHOOK)
		return 4;

	const HDC screen = GetDC(NULL);
	const int dpi = GetDeviceCaps(screen, LOGPIXELSY);
	ReleaseDC(NULL, screen);
	LOGFONTW font = {-MulDiv(12, dpi, 72), 0, 0, 0, FW_BOLD, FALSE, TRUE, FALSE, DEFAULT_CHARSET};
	CHOOSEFONTW choice = {sizeof choice, owner, NULL, &font, 0, CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_EFFECTS | CF_ENABLEHOOK, RGB(255, 0, 0), 0, font_hook};
	hooked = FALSE;
	if (!ChooseFontW(&choice) || !hooked)
		return 10;
	if (choice.iPointSize != 200 || font.lfHeight != -MulDiv(20, dpi, 72) || !font.lfFaceName[0])
		return 11;
	if (!font.lfUnderline || font.lfStrikeOut || choice.rgbColors != RGB(255, 0, 0) || !(choice.nFontType & SCREEN_FONTTYPE))
		return 12;
	choice.Flags |= CF_LIMITSIZE;
	choice.nSizeMin = 10;
	choice.nSizeMax = 5;
	if (ChooseFontW(&choice) || CommDlgExtendedError() != CFERR_MAXLESSTHANMIN)
		return 13;

	char title[16];
	if (GetFileTitleA("C:\\folder\\file.txt", title, sizeof title) || lstrcmpA(title, "file.txt") || GetFileTitleA("C:\\folder\\file.txt", title, 4) != 9)
		return 14;
	OPENFILENAMEA open = {12};
	if (GetOpenFileNameA(&open) || CommDlgExtendedError() != CDERR_STRUCTSIZE)
		return 15;
	return check_find(owner);
}
