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

static int check_document(void)
{
	static const char markup[] = "<html><head><title>small</title></head><body><p id=one>text</p>"
								 "<script>one.innerText = 'by ' + one.tagName;</script></body></html>";
	CLSID clsid;
	IHTMLDocument2 *document;
	IHTMLDocument3 *third;
	IPersistStreamInit *persist;
	IHTMLElement *element, *body;
	IDispatch *names;
	IStream *stream;
	SAFEARRAY *list;
	VARIANT *value;
	BSTR text;
	LPOLESTR name = (LPOLESTR)L"title";
	DISPID id = 0;
	CHECK(CLSIDFromProgID(L"htmlfile", &clsid) == S_OK && IsEqualGUID(&clsid, &CLSID_HTMLDocument));
	CHECK(CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IHTMLDocument2, (void **)&document) == S_OK);
	CHECK(IHTMLDocument2_QueryInterface(document, &IID_IDispatch, (void **)&names) == S_OK);
	CHECK(IDispatch_GetIDsOfNames(names, &IID_NULL, &name, 1, LOCALE_USER_DEFAULT, &id) == S_OK && id == DISPID_IHTMLDOCUMENT2_TITLE);
	IDispatch_Release(names);
	CHECK(IHTMLDocument2_QueryInterface(document, &IID_IPersistStreamInit, (void **)&persist) == S_OK);
	CHECK(CreateStreamOnHGlobal(NULL, TRUE, &stream) == S_OK && IStream_Write(stream, markup, sizeof markup - 1, NULL) == S_OK);
	CHECK(IStream_Seek(stream, (LARGE_INTEGER){{0}}, STREAM_SEEK_SET, NULL) == S_OK);
	CHECK(IPersistStreamInit_Load(persist, stream) == S_OK);
	IStream_Release(stream);
	CHECK(settled(document, NULL));
	CHECK(IHTMLDocument2_get_title(document, &text) == S_OK && !lstrcmpW(text, L"small"));
	SysFreeString(text);
	CHECK(IHTMLDocument2_QueryInterface(document, &IID_IHTMLDocument3, (void **)&third) == S_OK);
	text = SysAllocString(L"one");
	CHECK(IHTMLDocument3_getElementById(third, text, &element) == S_OK && element && reads(element, L"by P"));
	IHTMLElement_Release(element);
	SysFreeString(text);
	/* A document that is written anew, as programs that make a page themselves do. */
	CHECK(IPersistStreamInit_InitNew(persist) == S_OK);
	IPersistStreamInit_Release(persist);
	CHECK((list = SafeArrayCreateVector(VT_VARIANT, 0, 1)) && SafeArrayAccessData(list, (void **)&value) == S_OK);
	V_VT(value) = VT_BSTR;
	V_BSTR(value) = SysAllocString(L"<b id=two>made</b> here");
	SafeArrayUnaccessData(list);
	CHECK(IHTMLDocument2_write(document, list) == S_OK && IHTMLDocument2_close(document) == S_OK);
	SafeArrayDestroy(list);
	CHECK(IHTMLDocument2_get_body(document, &body) == S_OK && body && reads(body, L"made here"));
	IHTMLElement_Release(body);
	IHTMLDocument3_Release(third);
	IHTMLDocument2_Release(document);
	return 0;
}

/* ---- the site of the control ---- */

static HRESULT WINAPI place_query(IOleInPlaceSite *face, REFIID riid, void **out);
static HRESULT WINAPI site_query(IOleClientSite *face, REFIID riid, void **out);
static ULONG WINAPI any_add_ref(void *face) { return 2; }
static ULONG WINAPI any_release(void *face) { return 1; }
static HRESULT WINAPI site_save(IOleClientSite *face) { return E_NOTIMPL; }
static HRESULT WINAPI site_moniker(IOleClientSite *face, DWORD assign, DWORD which, IMoniker **out) { return E_NOTIMPL; }
static HRESULT WINAPI site_container(IOleClientSite *face, IOleContainer **out) { return *out = NULL, E_NOINTERFACE; }
static HRESULT WINAPI site_show(IOleClientSite *face) { return S_OK; }
static HRESULT WINAPI site_shown(IOleClientSite *face, BOOL show) { return S_OK; }
static HRESULT WINAPI site_layout(IOleClientSite *face) { return E_NOTIMPL; }
static HRESULT WINAPI place_window(IOleInPlaceSite *face, HWND *out) { return *out = host, S_OK; }
static HRESULT WINAPI place_flag(IOleInPlaceSite *face, BOOL flag) { return S_OK; }
static HRESULT WINAPI place_ok(IOleInPlaceSite *face) { return S_OK; }
static HRESULT WINAPI place_scroll(IOleInPlaceSite *face, SIZE by) { return E_NOTIMPL; }
static HRESULT WINAPI place_moved(IOleInPlaceSite *face, LPCRECT box) { return S_OK; }

static HRESULT WINAPI place_context(IOleInPlaceSite *face, IOleInPlaceFrame **frame, IOleInPlaceUIWindow **window, LPRECT box, LPRECT clip,
	LPOLEINPLACEFRAMEINFO info)
{
	*frame = NULL;
	*window = NULL;
	SetRect(box, 0, 0, 400, 300);
	*clip = *box;
	info->hwndFrame = host;
	return S_OK;
}

static IOleClientSiteVtbl site_methods = {site_query, (void *)any_add_ref, (void *)any_release, site_save, site_moniker, site_container, site_show,
	site_shown, site_layout};
static IOleInPlaceSiteVtbl place_methods = {place_query, (void *)any_add_ref, (void *)any_release, place_window, place_flag, place_ok, place_ok, place_ok,
	place_context, place_scroll, place_flag, place_ok, place_ok, place_ok, place_moved};
static IOleClientSite site = {&site_methods};
static IOleInPlaceSite place = {&place_methods};

static HRESULT WINAPI site_query(IOleClientSite *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IOleClientSite) ? (void *)&site
		: IsEqualGUID(riid, &IID_IOleInPlaceSite) || IsEqualGUID(riid, &IID_IOleWindow) ? (void *)&place : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT WINAPI place_query(IOleInPlaceSite *face, REFIID riid, void **out) { return site_query(&site, riid, out); }

static BOOL is_red(void)
{
	const HWND inside = GetWindow(host, GW_CHILD);
	const HDC screen = GetDC(host), dc = CreateCompatibleDC(screen);
	const HBITMAP picture = CreateCompatibleBitmap(screen, 400, 300), before = SelectObject(dc, picture);
	COLORREF within, outside;
	SendMessageW(inside, WM_PRINT, (WPARAM)dc, PRF_CLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
	within = GetPixel(dc, 60, 50);
	outside = GetPixel(dc, 10, 50);
	SelectObject(dc, before);
	DeleteObject(picture);
	DeleteDC(dc);
	ReleaseDC(host, screen);
	return within == RGB(255, 0, 0) && outside == RGB(255, 255, 255);
}

static int check_browser(void)
{
	WCHAR path[MAX_PATH];
	IWebBrowser2 *browser;
	IOleObject *object;
	IDispatch *names;
	IHTMLDocument2 *document;
	READYSTATE state;
	VARIANT address;
	RECT box = {0, 0, 400, 300};
	BSTR title = NULL, wanted;
	WCHAR kept[32];
	CHECK((host = CreateWindowExW(0, L"Static", L"host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 440, 360, NULL, NULL, NULL, NULL)));
	CHECK(CoCreateInstance(&CLSID_WebBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IWebBrowser2, (void **)&browser) == S_OK);
	CHECK(IWebBrowser2_QueryInterface(browser, &IID_IOleObject, (void **)&object) == S_OK);
	CHECK(IOleObject_SetClientSite(object, &site) == S_OK);
	CHECK(IOleObject_DoVerb(object, OLEIVERB_INPLACEACTIVATE, NULL, &site, 0, host, &box) == S_OK);
	GetModuleFileNameW(NULL, path, MAX_PATH);
	PathRemoveFileSpecW(path);
	PathAppendW(path, L"page_tests.html");
	V_VT(&address) = VT_BSTR;
	V_BSTR(&address) = SysAllocString(path);
	CHECK(IWebBrowser2_Navigate2(browser, &address, NULL, NULL, NULL, NULL) == S_OK);
	VariantClear(&address);
	CHECK(IWebBrowser2_get_Document(browser, &names) == S_OK && names);
	CHECK(IDispatch_QueryInterface(names, &IID_IHTMLDocument2, (void **)&document) == S_OK);
	IDispatch_Release(names);
	CHECK(settled(document, L"running"));
	CHECK(IHTMLDocument2_get_title(document, &title) == S_OK && title);
	say(title);
	lstrcpynW(kept, title, ARRAYSIZE(kept));
	SysFreeString(title);
	CHECK(StrCmpNW(kept, L"FAIL", 4));
	CHECK(IWebBrowser2_get_ReadyState(browser, &state) == S_OK && state == READYSTATE_COMPLETE);
	CHECK(IWebBrowser2_get_LocationName(browser, &title) == S_OK && !StrCmpNW(title, kept, 4));
	SysFreeString(title);
	CHECK(is_red());
	/* There and back again. */
	wanted = SysAllocString(L"about:blank");
	CHECK(IWebBrowser2_Navigate(browser, wanted, NULL, NULL, NULL, NULL) == S_OK);
	SysFreeString(wanted);
	IHTMLDocument2_Release(document);
	CHECK(IWebBrowser2_GoBack(browser) == S_OK && IWebBrowser2_GoBack(browser) == E_FAIL);
	CHECK(IWebBrowser2_get_LocationURL(browser, &title) == S_OK && StrStrIW(title, L"page_tests.html"));
	SysFreeString(title);
	CHECK(IOleObject_Close(object, OLECLOSE_NOSAVE) == S_OK && IOleObject_SetClientSite(object, NULL) == S_OK);
	IOleObject_Release(object);
	CHECK(!IWebBrowser2_Release(browser));
	DestroyWindow(host);
	return 0;
}

int raven_entry(void)
{
	WCHAR line[64];
	int failed;
	OleInitialize(NULL);
	failed = check_document();
	if (!failed)
		failed = check_browser();
	OleUninitialize();
	wsprintfW(line, failed ? L"FAIL at line %d" : L"%d checks passed by the program", failed ? failed : checks);
	say(line);
	ExitProcess(failed != 0);
}
