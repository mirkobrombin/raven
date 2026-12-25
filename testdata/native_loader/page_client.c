/* The document of the HTML component by itself and in the WebBrowser control, which shows page_tests.html, beside the program. The page checks
 * itself and leaves the result in its title. The line of the first check of the program that failed is said. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <ole2.h>
#include <olectl.h>
#include <mshtml.h>
#include <mshtmdid.h>
#include <exdisp.h>
#include <exdispid.h>
#include <shlwapi.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;
static HWND host;

static void say(const WCHAR *text)
{
	char line[4096];
	const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, line, sizeof line - 2, NULL, NULL);
	DWORD written;
	if (length <= 0)
		return;
	line[length - 1] = '\n';
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, length, &written, NULL);
}

/* Until the document is ready and its title is no longer the one it came with. */
static BOOL settled(IHTMLDocument2 *document, const WCHAR *title)
{
	const DWORD start = GetTickCount();
	BOOL ready = FALSE;
	while (!ready && GetTickCount() - start < 30000) {
		MSG message;
		BSTR state = NULL, own = NULL;
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		IHTMLDocument2_get_readyState(document, &state);
		IHTMLDocument2_get_title(document, &own);
		ready = state && !lstrcmpW(state, L"complete") && (!title || (own && lstrcmpW(own, title)));
		SysFreeString(state);
		SysFreeString(own);
		if (!ready)
			MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
	}
	return ready;
}

static BOOL reads(IHTMLElement *element, const WCHAR *wanted)
{
	BSTR text = NULL;
	BOOL same;
	IHTMLElement_get_innerText(element, &text);
	same = text && !lstrcmpW(text, wanted);
	SysFreeString(text);
	return same;
}
