/* Text composed by the input method of the desktop, which scripts/native-input-method.py plays, for a window of one process inside a window
 * of another, as a page engine's text box lies in the program that shows the page. The program starts itself again with its window's handle;
 * the second process makes a child there and takes the keyboard, and what is composed reaches the child alone. The exit code is the line of
 * the first check that failed. */
#include <windows.h>
#include <imm.h>

static const WCHAR outer_class[] = L"RavenInputOuter", guest_class[] = L"RavenInputGuest";
static const WCHAR first[] = L"\x306b", second[] = L"\x65e5\x672c", settled[] = L"\x65e5\x672c\x8a9e";
static int changes, characters;
static BOOL composing;

static void fail(int line) { ExitProcess(line & 255 ? line : line + 1); }

#define CHECK(condition) do { if (!(condition)) fail(__LINE__); } while (0)

static BOOL holds(HWND window, DWORD index, const WCHAR *wanted)
{
	const HIMC context = ImmGetContext(window);
	WCHAR text[16] = {0};
	const LONG size = ImmGetCompositionStringW(context, index, text, sizeof text - sizeof *text);
	ImmReleaseContext(window, context);
	return size == lstrlenW(wanted) * (LONG)sizeof *text && !lstrcmpW(text, wanted);
}

static LRESULT CALLBACK guest_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message) {
	case WM_IME_STARTCOMPOSITION:
		CHECK(!composing);
		composing = TRUE;
		break;
	case WM_IME_COMPOSITION:
		CHECK(composing);
		if (++changes <= 2)
			CHECK((lparam & (GCS_COMPSTR | GCS_RESULTSTR)) == GCS_COMPSTR && holds(window, GCS_COMPSTR, changes == 1 ? first : second));
		else
			CHECK((lparam & GCS_RESULTSTR) && holds(window, GCS_RESULTSTR, settled));
		break;
	case WM_IME_ENDCOMPOSITION:
		CHECK(composing && changes == 3);
		composing = FALSE;
		break;
	case WM_CHAR:
		CHECK(!composing && characters < 3 && wparam == settled[characters]);
		if (++characters == 3)
			PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static LRESULT CALLBACK outer_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	CHECK(message != WM_IME_STARTCOMPOSITION && message != WM_IME_COMPOSITION && message != WM_CHAR);
	return DefWindowProcW(window, message, wparam, lparam);
}

static void run_guest(HWND parent)
{
	MSG message;
	const HWND guest = CreateWindowExW(0, guest_class, L"", WS_CHILD | WS_VISIBLE, 20, 10, 160, 60, parent, NULL, GetModuleHandleW(NULL), NULL);
	CHECK(guest);
	SetFocus(guest);
	CHECK(GetFocus() == guest);
	while (GetMessageW(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	CHECK(characters == 3);
	ExitProcess(0);
}

#ifdef __i386__
__attribute__((force_align_arg_pointer))
#endif
void raven_entry(void)
{
	WNDCLASSW definition = {.lpfnWndProc = guest_procedure, .hInstance = GetModuleHandleW(NULL), .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1),
		.lpszClassName = guest_class};
	const WCHAR *line = GetCommandLineW();
	WCHAR path[MAX_PATH], command[MAX_PATH + 32];
	STARTUPINFOW startup = {.cb = sizeof startup};
	PROCESS_INFORMATION information;
	DWORD code;
	MSG message;
	HWND outer;
	CHECK(RegisterClassW(&definition));
	for (; *line; ++line)
		if (line[0] == '/' && line[1] == 'g' && line[2] == ':') {
			ULONG_PTR parent = 0;
			for (line += 3; *line >= '0' && *line <= '9'; ++line)
				parent = parent * 10 + (ULONG_PTR)(*line - '0');
			run_guest((HWND)parent);
		}
	definition.lpfnWndProc = outer_procedure;
	definition.lpszClassName = outer_class;
	CHECK(RegisterClassW(&definition));
	outer = CreateWindowExW(0, outer_class, L"Outer", WS_OVERLAPPEDWINDOW, 40, 40, 400, 240, NULL, NULL, definition.hInstance, NULL);
	CHECK(outer && GetModuleFileNameW(NULL, path, MAX_PATH));
	/* The outer window takes no composed text, so the input method wakes for the guest alone. */
	ImmAssociateContext(outer, NULL);
	ShowWindow(outer, SW_SHOWNORMAL);
	wsprintfW(command, L"\"%s\" /g:%lu", path, (DWORD)(ULONG_PTR)outer);
	CHECK(CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &information));
	while (MsgWaitForMultipleObjects(1, &information.hProcess, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0)
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	CHECK(GetExitCodeProcess(information.hProcess, &code));
	ExitProcess(code);
}
