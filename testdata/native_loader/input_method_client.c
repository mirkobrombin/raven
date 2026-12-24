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
