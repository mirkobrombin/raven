/* The windows of help files: book.chm, beside the program, through HtmlHelp and through hh.exe, and an HTML application through mshta.exe. The line
 * of the first check that failed is said. */
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <initguid.h>
#include <ole2.h>
#include <mshtml.h>
#include <exdisp.h>
#include <shlwapi.h>
#include <htmlhelp.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

enum { NOTIFY = 42 };

static int checks;
static WCHAR folder[MAX_PATH], book[MAX_PATH];
static HWND desk;
static char reached[600];
static int created;
static HWND (WINAPI *help)(HWND, LPCWSTR, UINT, DWORD_PTR);
static HWND (WINAPI *plain_help)(HWND, LPCSTR, UINT, DWORD_PTR);

static LRESULT CALLBACK desk_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	if (message == WM_NOTIFY && word == NOTIFY) {
		const HHN_NOTIFY *const about = (const HHN_NOTIFY *)value;
		if (about->hdr.code == (UINT)HHN_NAVCOMPLETE && about->pszUrl)
			lstrcpynA(reached, about->pszUrl, sizeof reached);
		created += about->hdr.code == (UINT)HHN_WINDOW_CREATE;
	}
	return DefWindowProcW(handle, message, word, value);
}

static void pump(DWORD wait)
{
	MSG message;
	MsgWaitForMultipleObjects(0, NULL, FALSE, wait, QS_ALLINPUT);
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
}

static BOOL arrives(const char *page)
{
	const DWORD start = GetTickCount();
	while (!StrStrIA(reached, page) && GetTickCount() - start < 20000)
		pump(10);
	if (!StrStrIA(reached, page))
		return FALSE;
	*reached = 0;
	return TRUE;
}

typedef struct {
	const WCHAR *kind, *text;
	HWND found;
} wanted;

static BOOL CALLBACK look(HWND handle, LPARAM value)
{
	wanted *const self = (wanted *)value;
	WCHAR kind[64], text[64];
	GetClassNameW(handle, kind, ARRAYSIZE(kind));
	GetWindowTextW(handle, text, ARRAYSIZE(text));
	if (lstrcmpiW(kind, self->kind) || (self->text && lstrcmpW(text, self->text)))
		return TRUE;
	self->found = handle;
	return FALSE;
}

static HWND part(HWND window, const WCHAR *kind, const WCHAR *text)
{
	wanted self = {kind, text, NULL};
	EnumChildWindows(window, look, (LPARAM)&self);
	return self.found;
}

/* The title of the document that was seen last, for the report of a failure. */
static WCHAR shown[64];

/* The document a window shows, as other programs ask it for. */
static BOOL shows(HWND window, const WCHAR *title)
{
	const DWORD start = GetTickCount();
	const HMODULE accessibility = LoadLibraryW(L"oleacc.dll");
	HRESULT (WINAPI *const take)(LRESULT, REFIID, WPARAM, void **) = (void *)GetProcAddress(accessibility, "ObjectFromLresult");
	BOOL same = FALSE;
	while (!same && GetTickCount() - start < 20000) {
		const HWND page = part(window, L"Internet Explorer_Server", NULL);
		IHTMLDocument2 *document;
		DWORD_PTR answer = 0;
		if (page && SendMessageTimeoutW(page, RegisterWindowMessageW(L"WM_HTML_GETOBJECT"), 0, 0, SMTO_NORMAL, 5000, &answer) && answer &&
			SUCCEEDED(take(answer, &IID_IHTMLDocument2, 0, (void **)&document))) {
			BSTR own = NULL;
			IHTMLDocument2_get_title(document, &own);
			same = own && !lstrcmpW(own, title);
			lstrcpynW(shown, own ? own : L"", ARRAYSIZE(shown));
			SysFreeString(own);
			IHTMLDocument2_Release(document);
		}
		if (!same)
			pump(20);
	}
	return same;
}

static int check_window(void)
{
	HH_WINTYPE *type = NULL;
	WCHAR name[MAX_PATH + 40], text[80];
	char plain[MAX_PATH];
	HWND window, tree;
	RECT box;
	lstrcpyW(name, book);
	lstrcatW(name, L"::/start.htm>book");
	window = help(desk, name, HH_DISPLAY_TOPIC, 0);
	CHECK(IsWindow(window) && IsWindowVisible(window));
	GetClassNameW(window, text, ARRAYSIZE(text));
	CHECK(!lstrcmpW(text, L"HH Parent"));
	GetWindowTextW(window, text, ARRAYSIZE(text));
	CHECK(!lstrcmpW(text, L"Book of Tests"));
	GetWindowRect(window, &box);
	CHECK(box.right - box.left == 700 && box.bottom - box.top == 500);
	CHECK(shows(window, L"Start"));
	CHECK(help(desk, L">book", HH_GET_WIN_HANDLE, 0) == window);
	CHECK(help(desk, L">book", HH_GET_WIN_TYPE, (DWORD_PTR)&type) == window && type && type->hwndHelp == window);
	CHECK(type->iNavWidth == 220 && !lstrcmpW((const WCHAR *)type->pszToc, L"book.hhc") && IsWindow(type->hwndHTML) && IsWindow(type->hwndToolBar));
	/* What it got the program gives back, with itself to be told of pages. */
	type->idNotify = NOTIFY;
	type->hwndCaller = desk;
	CHECK(help(desk, NULL, HH_SET_WIN_TYPE, (DWORD_PTR)type) != NULL);
	CHECK(!lstrcmpW((const WCHAR *)type->pszToc, L"book.hhc"));

	/* The contents, and pages by number, with the contents going along. */
	tree = part(window, WC_TREEVIEWW, NULL);
	CHECK(tree && SendMessageW(tree, TVM_GETCOUNT, 0, 0) == 3);
	CHECK(help(desk, book, HH_HELP_CONTEXT, 1002) == window && arrives("::/pages/second.htm"));
	CHECK(shows(window, L"Second"));
	CHECK(SendMessageW(tree, TVM_GETNEXTITEM, TVGN_CARET, 0) != 0);
	SendMessageW(window, WM_COMMAND, IDTB_BACK, 0);
	CHECK(arrives("::/start.htm"));
	SendMessageW(window, WM_COMMAND, IDTB_CONTRACT, 0);
	CHECK(!IsWindowVisible(tree) && !IsWindowVisible(type->hwndNavigation));
	SendMessageW(window, WM_COMMAND, IDTB_EXPAND, 0);
	CHECK(IsWindowVisible(tree));

	/* The other kind of program. */
	WideCharToMultiByte(CP_ACP, 0, book, -1, plain, sizeof plain, NULL, NULL);
	CHECK(plain_help(desk, plain, HH_DISPLAY_TOPIC, (DWORD_PTR)"pages/second.htm#end") == window && arrives("::/pages/second.htm#end"));
	return 0;
}

static int check_finding(void)
{
	const HWND window = help(desk, L">book", HH_GET_WIN_HANDLE, 0);
	HH_AKLINK link = {sizeof link};
	HH_FTS_QUERY query = {sizeof query};
	HWND list, field;
	WCHAR text[80];
	link.pszKeywords = (LPCTSTR)L"nothing;START";
	CHECK(help(desk, book, HH_KEYWORD_LOOKUP, (DWORD_PTR)&link) == window && arrives("::/start.htm"));
	link.pszKeywords = (LPCTSTR)L"last page";
	CHECK(help(desk, book, HH_ALINK_LOOKUP, (DWORD_PTR)&link) == window && arrives("::/pages/second.htm"));
	link.pszKeywords = (LPCTSTR)L"unknown";
	link.pszUrl = (LPCTSTR)L"start.htm";
	CHECK(help(desk, book, HH_ALINK_LOOKUP, (DWORD_PTR)&link) == window && arrives("::/start.htm"));

	CHECK(help(desk, book, HH_DISPLAY_INDEX, (DWORD_PTR)L"sec") == window);
	field = part(window, L"Edit", L"sec");
	CHECK(field && IsWindowVisible(field));
	list = GetWindow(field, GW_HWNDNEXT);
	while (list && (!GetClassNameW(list, text, ARRAYSIZE(text)) || lstrcmpiW(text, L"ListBox")))
		list = GetWindow(list, GW_HWNDNEXT);
	CHECK(list && SendMessageW(list, LB_GETCOUNT, 0, 0) == 2 && SendMessageW(list, LB_GETCURSEL, 0, 0) == 1);

	query.pszSearchQuery = (LPCTSTR)L"\"back to\"";
	CHECK(help(desk, book, HH_DISPLAY_SEARCH, (DWORD_PTR)&query) == window);
	field = part(window, L"Edit", L"\"back to\"");
	CHECK(field && IsWindowVisible(field));
	list = GetWindow(field, GW_HWNDNEXT);
	while (list && (!GetClassNameW(list, text, ARRAYSIZE(text)) || lstrcmpiW(text, L"ListBox")))
		list = GetWindow(list, GW_HWNDNEXT);
	CHECK(list && SendMessageW(list, LB_GETCOUNT, 0, 0) == 1 && SendMessageW(list, LB_GETTEXT, 0, (LPARAM)text) == 6 && !lstrcmpW(text, L"Second"));
	return 0;
}

static int check_popup(void)
{
	HH_POPUP about = {sizeof about};
	WCHAR name[MAX_PATH + 40];
	HWND first, second;
	RECT one, other;
	about.pt.x = about.pt.y = 200;
	about.clrForeground = about.clrBackground = (COLORREF)-1;
	SetRect(&about.rcMargins, -1, -1, -1, -1);
	about.pszText = (LPCTSTR)L"A line";
	first = help(desk, NULL, HH_DISPLAY_TEXT_POPUP, (DWORD_PTR)&about);
	CHECK(IsWindow(first) && IsWindowVisible(first));
	GetWindowRect(first, &one);
	about.idString = 7;
	lstrcpyW(name, book);
	lstrcatW(name, L"::/cshelp.txt");
	second = help(desk, name, HH_DISPLAY_TEXT_POPUP, (DWORD_PTR)&about);
	CHECK(IsWindow(second));
	GetWindowRect(second, &other);
	CHECK(other.right - other.left > one.right - one.left);
	SendMessageW(second, WM_LBUTTONDOWN, 0, 0);
	CHECK(!IsWindow(second));
	about.idString = 8;
	CHECK(!help(desk, name, HH_DISPLAY_TEXT_POPUP, (DWORD_PTR)&about));
	if (IsWindow(first))
		SendMessageW(first, WM_CLOSE, 0, 0);
	return 0;
}

static BOOL run(const WCHAR *program, const WCHAR *line, DWORD *left)
{
	WCHAR whole[1200];
	STARTUPINFOW about = {sizeof about};
	PROCESS_INFORMATION made;
	BOOL ended;
	wnsprintfW(whole, ARRAYSIZE(whole), L"\"%s\" %s", program, line);
	if (!CreateProcessW(program, whole, NULL, NULL, FALSE, 0, NULL, folder, &about, &made))
		return FALSE;
	ended = WaitForSingleObject(made.hProcess, 40000) == WAIT_OBJECT_0;
	if (!ended)
		TerminateProcess(made.hProcess, 99);
	GetExitCodeProcess(made.hProcess, left);
	CloseHandle(made.hThread);
	CloseHandle(made.hProcess);
	return ended;
}

static BOOL file_reads(const WCHAR *name, const char *wanted)
{
	WCHAR path[MAX_PATH];
	char text[400] = "";
	DWORD got = 0;
	HANDLE file;
	PathCombineW(path, folder, name);
	file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	ReadFile(file, text, sizeof text - 1, &got, NULL);
	CloseHandle(file);
	return !StrCmpNA(text, wanted, lstrlenA(wanted));
}

static int check_programs(void)
{
	WCHAR program[MAX_PATH], line[2 * MAX_PATH + 40], made[MAX_PATH];
	DWORD left = 77;
	GetWindowsDirectoryW(program, ARRAYSIZE(program));
	PathAppendW(program, sizeof(void *) == 8 ? L"hh.exe" : L"SysWOW64\\hh.exe");
	wnsprintfW(line, ARRAYSIZE(line), L"-decompile \"%s\\taken\" \"%s\"", folder, book);
	CHECK(run(program, line, &left) && !left);
	CHECK(file_reads(L"taken\\start.htm", "<html><head><title>Start") && file_reads(L"taken\\data\\numbers.txt", "line 0 of the numbers"));
	CHECK(!file_reads(L"taken\\#SYSTEM", ""));

	PathCombineW(made, folder, L"application.txt");
	DeleteFileW(made);
	GetSystemDirectoryW(program, ARRAYSIZE(program));
	PathAppendW(program, L"mshta.exe");
	wnsprintfW(line, ARRAYSIZE(line), L"\"%s\\application_tests.hta\" one two", folder);
	CHECK(run(program, line, &left) && !left);
	CHECK(file_reads(L"application.txt", "Application of Tests|two|HTML Application Host Window Class|yes"));
	return 0;
}

int raven_entry(void)
{
	WNDCLASSW kind = {0, desk_proc, 0, 0, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"RavenHelpTest"};
	const HMODULE library = LoadLibraryW(L"hhctrl.ocx");
	HWND window;
	char text[128];
	DWORD done;
	int line;
	GetModuleFileNameW(NULL, folder, MAX_PATH);
	PathRemoveFileSpecW(folder);
	PathCombineW(book, folder, L"book.chm");
	RegisterClassW(&kind);
	desk = CreateWindowExW(0, kind.lpszClassName, L"Desk", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 100, NULL, NULL, kind.hInstance, NULL);
	help = library ? (void *)GetProcAddress(library, "HtmlHelpW") : NULL;
	plain_help = library ? (void *)GetProcAddress(library, (LPCSTR)14) : NULL;
	line = CoInitialize(NULL) != S_OK || !desk || !help || !plain_help ? __LINE__ : 0;
	if (!line && !(line = check_window()) && !(line = check_finding()) && !(line = check_popup())) {
		window = help(desk, L">book", HH_GET_WIN_HANDLE, 0);
		help(NULL, NULL, HH_CLOSE_ALL, 0);
		line = IsWindow(window) || created ? __LINE__ : check_programs();
	}
	if (line)
		wsprintfA(text, "FAIL at line %d, the document is \"%S\"\r\n", line, shown);
	else
		wsprintfA(text, "%d checks passed\r\n", checks);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
	ExitProcess(line != 0);
}
