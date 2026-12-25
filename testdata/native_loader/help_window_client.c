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
