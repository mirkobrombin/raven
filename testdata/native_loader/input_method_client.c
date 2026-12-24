/* Text composed by the input method of the desktop, which scripts/native-input-method.py plays. A window that looks at the messages of
 * input methods, an edit control and a window without an input context take the keyboard in turn. The exit code is the line of the first
 * check that failed. */
#include <windows.h>
#include <imm.h>

static HWND window, edit, game;
static int stage, characters;
static BOOL composing;

static void fail(int line) { ExitProcess(line & 255 ? line : line + 1); }

#define CHECK(condition) do { if (!(condition)) fail(__LINE__); } while (0)

static void say(const char *what, WPARAM wparam, LPARAM lparam)
{
	char line[96];
	DWORD written;
	const int length = wsprintfA(line, "%d %s %lx %lx\n", stage, what, (unsigned long)wparam, (unsigned long)lparam);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, length, &written, NULL);
}

static BOOL holds(DWORD index, const WCHAR *wanted)
{
	const HIMC context = ImmGetContext(window);
	const LONG size = lstrlenW(wanted) * sizeof(WCHAR);
	WCHAR text[16] = {0};
	const BOOL same = ImmGetCompositionStringW(context, index, NULL, 0) == size &&
		ImmGetCompositionStringW(context, index, text, sizeof text) == size && !lstrcmpW(text, wanted);
	ImmReleaseContext(window, context);
	return same;
}

/* What the window and the default window made of what is being composed. */
static void composed(int number)
{
	const HIMC context = ImmGetContext(window);
	const HWND shown = FindWindowW(L"RavenComposition", NULL);
	BYTE attributes[8];
	DWORD clauses[8];
	RECT area;
	POINT place = {30, 40};
	CHECK(shown && IsWindowVisible(shown) && GetWindowRect(shown, &area) && ClientToScreen(window, &place));
	CHECK(area.left <= place.x && area.left >= place.x - 4 && area.top <= place.y && area.top >= place.y - 4);
	CHECK(area.right > area.left + 6 && area.bottom > area.top + 6);
	if (number == 1) {
		CHECK(holds(GCS_COMPSTR, L"\x306b") && ImmGetCompositionStringW(context, GCS_CURSORPOS, NULL, 0) == 1);
		CHECK(ImmGetCompositionStringW(context, GCS_COMPATTR, attributes, sizeof attributes) == 1 && attributes[0] == ATTR_INPUT);
	} else {
		CHECK(holds(GCS_COMPSTR, L"\x65e5\x672c"));
		CHECK(ImmGetCompositionStringW(context, GCS_COMPATTR, attributes, sizeof attributes) == 2);
		CHECK(attributes[0] == ATTR_TARGET_CONVERTED && attributes[1] == ATTR_TARGET_CONVERTED);
		CHECK(ImmGetCompositionStringW(context, GCS_COMPCLAUSE, clauses, sizeof clauses) == 8 && !clauses[0] && clauses[1] == 2);
	}
	ImmReleaseContext(window, context);
}

static LRESULT CALLBACK window_procedure(HWND handle, UINT message, WPARAM wparam, LPARAM lparam)
{
	static const WCHAR first[] = L"\x65e5\x672c\x8a9e", last[] = L"end";
	static int changes;
	LRESULT result;
	switch (message) {
	case WM_KEYDOWN:
		say("key", wparam, lparam);
		CHECK(wparam == VK_PROCESSKEY && handle == window);
		return 0;
	case WM_IME_SETCONTEXT:
		say("context", wparam, lparam);
		break;
	case WM_IME_STARTCOMPOSITION: {
		COMPOSITIONFORM form = {CFS_POINT, {30, 40}, {0, 0, 0, 0}};
		say("start", wparam, lparam);
		CHECK(!composing && handle == window);
		composing = TRUE;
		CHECK(ImmSetCompositionWindow(ImmGetContext(window), &form));
		break;
	}
	case WM_IME_COMPOSITION:
		say("composition", wparam, lparam);
		CHECK(composing);
		++changes;
		if (stage == 0) {
			if (changes <= 2) {
				CHECK((lparam & (GCS_COMPSTR | GCS_RESULTSTR)) == GCS_COMPSTR);
				result = DefWindowProcW(handle, message, wparam, lparam);
				composed(changes);
				return result;
			}
			CHECK((lparam & (GCS_COMPSTR | GCS_RESULTSTR)) == GCS_RESULTSTR && holds(GCS_RESULTSTR, first) && holds(GCS_COMPSTR, L""));
		} else if (lparam & GCS_COMPSTR) {
			/* The program ends it itself: the first is given up, the second settled. */
			PostMessageW(window, WM_APP, stage == 2 ? CPS_CANCEL : CPS_COMPLETE, 0);
		} else if (stage == 2) {
			CHECK(!lparam);
		} else if (stage == 3) {
			CHECK(holds(GCS_RESULTSTR, L"y"));
		} else {
			CHECK(holds(GCS_RESULTSTR, last));
		}
		break;
	case WM_IME_ENDCOMPOSITION:
		say("end", wparam, lparam);
		CHECK(composing);
		composing = FALSE;
		result = DefWindowProcW(handle, message, wparam, lparam);
		CHECK(!FindWindowW(L"RavenComposition", NULL));
		return result;
	case WM_APP:
		CHECK(ImmNotifyIME(ImmGetContext(window), NI_COMPOSITIONSTR, (DWORD)wparam, 0) && !composing);
		CHECK(wparam == CPS_COMPLETE || stage == 2);
		stage = 3;
		return 0;
	case WM_CHAR:
		say("character", wparam, lparam);
		CHECK(handle == window && !composing);
		if (stage == 0) {
			CHECK(wparam == first[characters++]);
			if (characters == 3) {
				stage = 1;
				characters = 0;
				SetFocus(edit);
			}
		} else if (stage == 3) {
			CHECK(wparam == 'y');
			stage = 4;
		} else {
			CHECK(stage == 4 && wparam == last[characters++]);
			if (characters == 3)
				ExitProcess(0);
		}
		return 0;
	case WM_COMMAND:
		if (HIWORD(wparam) == EN_CHANGE && stage == 1) {
			WCHAR text[8];
			GetWindowTextW(edit, text, 8);
			say("edit", text[0], text[1]);
			CHECK(!lstrcmpW(text, L"\x6f22") || !lstrcmpW(text, L"\x6f22\x5b57"));
			if (text[1]) {
				stage = 2;
				SetFocus(game);
				CHECK(!ImmGetContext(game));
				SetTimer(window, 1, 1500, NULL);
			}
		}
		return 0;
	case WM_TIMER:
		CHECK(wparam == 1);
		KillTimer(window, 1);
		SetFocus(window);
		return 0;
	case WM_DESTROY:
		fail(__LINE__);
	}
	return DefWindowProcW(handle, message, wparam, lparam);
}

/* What imm32 says before any text comes. */
static void ask(void)
{
	const HIMC context = ImmGetContext(window), own = ImmCreateContext();
	WCHAR name[64];
	CHECK(context && ImmGetContext(edit) == context && own && own != context);
	CHECK(ImmGetDefaultIMEWnd(window) && ImmGetDefaultIMEWnd(window) == ImmGetDefaultIMEWnd(NULL));
	CHECK(ImmAssociateContext(edit, own) == context && ImmGetContext(edit) == own);
	CHECK(ImmAssociateContextEx(edit, NULL, IACE_DEFAULT) && ImmGetContext(edit) == context && ImmDestroyContext(own));
	CHECK(!ImmDestroyContext(context) && ImmAssociateContext(game, NULL) == context && !ImmGetContext(game));
	CHECK(ImmGetOpenStatus(context) && ImmIsIME(GetKeyboardLayout(0)) && ImmGetDescriptionW(GetKeyboardLayout(0), name, 64) && name[0]);
	CHECK(ImmGetProperty(GetKeyboardLayout(0), IGP_PROPERTY) & IME_PROP_UNICODE);
	CHECK(ImmGetCompositionStringW(context, GCS_COMPSTR, NULL, 0) == 0);
}

int raven_entry(void)
{
	WNDCLASSW definition = {0};
	MSG message;
	definition.lpfnWndProc = window_procedure;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
	definition.lpszClassName = L"InputMethodTest";
	CHECK(RegisterClassW(&definition));
	CHECK((window = CreateWindowExW(0, definition.lpszClassName, L"Input method", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 500, 300, NULL, NULL,
		definition.hInstance, NULL)));
	CHECK((edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER, 10, 100, 200, 30, window, (HMENU)1, definition.hInstance, NULL)));
	CHECK((game = CreateWindowExW(0, definition.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 10, 150, 200, 30, window, NULL, definition.hInstance, NULL)));
	ask();
	SetFocus(window);
	while (GetMessageW(&message, NULL, 0, 0) > 0) {
		if (message.message == WM_KEYDOWN && message.wParam == VK_PROCESSKEY && message.hwnd == window)
			CHECK(ImmGetVirtualKey(window) == VK_PROCESSKEY);
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	fail(__LINE__);
	return 0;
}
