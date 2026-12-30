// A dialog whose procedure puts another in its place at the first message, as the dialogs of ATL do: WM_SETFONT is that message, and
// WM_INITDIALOG goes to the procedure that stands there by then. Returns 0, or the line of the first check that failed.
#include <windows.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static int first_calls, starts;
static UINT first_message;
static LPARAM parameter;

static INT_PTR CALLBACK lasting(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_INITDIALOG) {
		++starts;
		parameter = lparam;
		SetWindowTextW(window, L"started");
		return wparam == 0;
	}
	return FALSE;
}

static INT_PTR CALLBACK first(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (!first_calls++)
		first_message = message;
	SetWindowLongPtrW(window, DWLP_DLGPROC, (LONG_PTR)lasting);
	return lasting(window, message, wparam, lparam);
}

static int check_dialog(BOOL wide)
{
	// The dialog's template, without controls: menu, class, title, then the size and name of its font.
	static const struct {
		DLGTEMPLATE head;
		WORD menu, class_name, title, size;
		WCHAR face[13];
	} __attribute__((packed, aligned(4))) template = {{WS_POPUP | WS_CAPTION | DS_SETFONT, 0, 0, 0, 0, 100, 50}, 0, 0, 0, 8, L"MS Shell Dlg"};
	WCHAR title[16];
	first_calls = starts = 0;
	const HWND window = wide ? CreateDialogIndirectParamW(GetModuleHandleW(NULL), &template.head, NULL, first, 42)
		: CreateDialogIndirectParamA(GetModuleHandleW(NULL), &template.head, NULL, first, 42);
	CHECK(window);
	CHECK(first_calls == 1 && first_message == WM_SETFONT);
	CHECK(starts == 1 && parameter == 42);
	CHECK(GetWindowTextW(window, title, 16) && !lstrcmpW(title, L"started"));
	CHECK(DestroyWindow(window));
	return 0;
}

int raven_entry(void)
{
	const int failed = check_dialog(TRUE);
	return failed ? failed : check_dialog(FALSE);
}
