// Windowless rich edit as microsoft-ui-xaml's text boxes drive it: text services made for a host of the program's own, asked for
// ITextServices2, given text, measured with TxGetNaturalSize2 and drawn with TxDrawD2D on a render target that records what it is
// asked to draw, read back through the text object model 2 as the text boxes read it, then shut down. The same exports come through
// msftedit.dll. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <richedit.h>
#include <imm.h>
#include <d2d1.h>
#include <dwrite.h>
#include <tom.h>
#include "host.h"

static const GUID iid_text_services2 = {0x8d33f741, 0xcf58, 0x11ce, {0xa8, 0x9d, 0x00, 0xaa, 0x00, 0x6c, 0xad, 0xc5}};
static const GUID iid_text_document2 = {0xc241f5e0, 0x7206, 0x11d8, {0xa2, 0xc7, 0x00, 0xa0, 0xd1, 0xd6, 0xc6, 0xb3}};

/* The host: a 200 by 40 client area, word-wrapped Arial at 12 points, an opaque background. */
static const RECT client = {0, 0, 200, 40};
static CHARFORMATW character = {sizeof(CHARFORMATW), CFM_FACE | CFM_SIZE | CFM_COLOR, 0, 240, 0, RGB(0, 0, 0), 0, 0, L"Arial"};
static PARAFORMAT paragraph = {sizeof(PARAFORMAT)};

static HRESULT STDMETHODCALLTYPE host_query(ITextHost *self, REFIID iid, void **out) { *out = NULL; return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE host_count(ITextHost *self) { return 1; }
static HDC RE_THIS host_get_dc(ITextHost *self) { return GetDC(NULL); }
static INT RE_THIS host_release_dc(ITextHost *self, HDC dc) { return ReleaseDC(NULL, dc); }
static BOOL RE_THIS host_bool_int_bool(ITextHost *self, INT a, BOOL b) { return TRUE; }
static BOOL RE_THIS host_bool_int_int(ITextHost *self, INT a, INT b) { return TRUE; }
static BOOL RE_THIS host_scroll_range(ITextHost *self, INT bar, LONG low, INT high, BOOL redraw) { return TRUE; }
static BOOL RE_THIS host_scroll_pos(ITextHost *self, INT bar, INT at, BOOL redraw) { return TRUE; }
static void RE_THIS host_invalidate(ITextHost *self, LPCRECT area, BOOL mode) {}
static void RE_THIS host_view_change(ITextHost *self, BOOL update) {}
static BOOL RE_THIS host_create_caret(ITextHost *self, HBITMAP bitmap, INT width, INT height) { return TRUE; }
static BOOL RE_THIS host_show_caret(ITextHost *self, BOOL show) { return TRUE; }
static BOOL RE_THIS host_caret_pos(ITextHost *self, INT x, INT y) { return TRUE; }
static BOOL RE_THIS host_set_timer(ITextHost *self, UINT id, UINT timeout) { return TRUE; }
static void RE_THIS host_kill_timer(ITextHost *self, UINT id) {}
static void RE_THIS host_scroll(ITextHost *self, INT dx, INT dy, LPCRECT scroll, LPCRECT clip, HRGN update, LPRECT out, UINT flags) {}
static void RE_THIS host_capture(ITextHost *self, BOOL capture) {}
static void RE_THIS host_focus(ITextHost *self) {}
static void RE_THIS host_cursor(ITextHost *self, HCURSOR cursor, BOOL text) {}
static BOOL RE_THIS host_point(ITextHost *self, LPPOINT point) { return TRUE; }
static HRESULT RE_THIS host_activate(ITextHost *self, LONG *cookie) { return S_OK; }
static HRESULT RE_THIS host_deactivate(ITextHost *self, LONG cookie) { return S_OK; }
static HRESULT RE_THIS host_client(ITextHost *self, LPRECT out) { *out = client; return S_OK; }
static HRESULT RE_THIS host_inset(ITextHost *self, LPRECT out) { SetRectEmpty(out); return S_OK; }
static HRESULT RE_THIS host_char_format(ITextHost *self, const CHARFORMATW **out) { *out = &character; return S_OK; }
static HRESULT RE_THIS host_para_format(ITextHost *self, const PARAFORMAT **out) { *out = &paragraph; return S_OK; }
static COLORREF RE_THIS host_color(ITextHost *self, INT index) { return GetSysColor(index); }
static HRESULT RE_THIS host_back_style(ITextHost *self, enum TXTBACKSTYLE *out) { *out = TXTBACK_OPAQUE; return S_OK; }
static HRESULT RE_THIS host_dword(ITextHost *self, DWORD *out) { *out = 0; return S_OK; }
static HRESULT RE_THIS host_password(ITextHost *self, WCHAR *out) { return S_FALSE; }
static HRESULT RE_THIS host_long(ITextHost *self, LONG *out) { *out = 0; return S_OK; }
static HRESULT RE_THIS host_extent(ITextHost *self, LPSIZEL out) { return E_NOTIMPL; }
static HRESULT RE_THIS host_char_change(ITextHost *self, const CHARFORMATW *format) { return S_OK; }
static HRESULT RE_THIS host_para_change(ITextHost *self, const PARAFORMAT *format) { return S_OK; }
static HRESULT RE_THIS host_bits(ITextHost *self, DWORD mask, DWORD *bits) { *bits = mask & (TXTBIT_RICHTEXT | TXTBIT_MULTILINE | TXTBIT_WORDWRAP); return S_OK; }
/* Every EN_CHANGE carries what changed, as microsoft-ui-xaml's text boxes read it. */
static int changes, bad_changes;
static HRESULT RE_THIS host_notify(ITextHost *self, DWORD code, void *data)
{
	if (code == EN_CHANGE) {
		const CHANGENOTIFY *change = data;
		changes++;
		if (!change || (change->dwChangeType & (CN_TEXTCHANGED | CN_NEWUNDO)) != (CN_TEXTCHANGED | CN_NEWUNDO))
			bad_changes++;
	}
	return S_OK;
}
static HIMC RE_THIS host_imm(ITextHost *self) { return NULL; }
static void RE_THIS host_imm_release(ITextHost *self, HIMC context) {}

static const ITextHostVtbl host_table = {host_query, host_count, host_count, host_get_dc, host_release_dc, host_bool_int_bool,
	host_bool_int_int, host_scroll_range, host_scroll_pos, host_invalidate, host_view_change, host_create_caret, host_show_caret,
	host_caret_pos, host_set_timer, host_kill_timer, host_scroll, host_capture, host_focus, host_cursor, host_point, host_point,
	host_activate, host_deactivate, host_client, host_inset, host_char_format, host_para_format, host_color, host_back_style, host_dword,
	host_dword, host_password, host_long, host_extent, host_char_change, host_para_change, host_bits, host_notify, host_imm,
	host_imm_release, host_long};
static ITextHost host = {&host_table};

/* The render target: only what drawing a document calls is answered; it counts rectangles, glyphs and clips. */
static int fills, glyphs, clips, bad_runs;
static const void *brush_table[] = {host_query, host_count, host_count};
static struct { const void **table; } brush = {brush_table};

static HRESULT STDMETHODCALLTYPE target_brush(void *self, const D2D1_COLOR_F *color, const D2D1_BRUSH_PROPERTIES *properties, void **out)
{
	*out = &brush;
	return S_OK;
}

static void STDMETHODCALLTYPE target_fill(void *self, const D2D1_RECT_F *area, void *paint) { fills++; }

static void STDMETHODCALLTYPE target_glyphs(void *self, D2D1_POINT_2F origin, const DWRITE_GLYPH_RUN *run, void *paint, DWRITE_MEASURING_MODE mode)
{
	if (!run->fontFace || !run->glyphOffsets || !run->glyphAdvances || run->fontEmSize <= 0 || origin.y <= 0 || origin.y > 40)
		bad_runs++;
	for (UINT32 index = 0; index < run->glyphCount; index++)
		if (!run->glyphIndices[index] || run->glyphAdvances[index] <= 0)
			bad_runs++;
	glyphs += run->glyphCount;
}

static void STDMETHODCALLTYPE target_clip(void *self, const D2D1_RECT_F *area, D2D1_ANTIALIAS_MODE mode) { clips++; }
static void STDMETHODCALLTYPE target_unclip(void *self) { clips--; }

static const void *target_table[57];
static struct { const void **table; } target = {target_table};

typedef HRESULT (WINAPI *create_function)(IUnknown *, ITextHost *, IUnknown **);
typedef HRESULT (WINAPI *shutdown_function)(IUnknown *);
#define SERVICE(object, slot, type) ((type)(*(void ***)(object))[slot])

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"riched20.dll");
	create_function create = library ? (create_function)(void *)GetProcAddress(library, "CreateTextServices") : NULL;
	shutdown_function shutdown = library ? (shutdown_function)(void *)GetProcAddress(library, "ShutdownTextServices") : NULL;
	IUnknown *made = NULL;
	void *services = NULL;
	if (!create || !shutdown)
		return 1;
	if (FAILED(create(NULL, &host, &made)) || !made)
		return 2;
	if (FAILED(made->lpVtbl->QueryInterface(made, &iid_text_services2, &services)) || !services)
		return 3;
	if (FAILED(SERVICE(services, 14, HRESULT (RE_THIS *)(void *, LPCWSTR))(services, L"Raven")))
		return 4;
	LRESULT dpi_set = 0;
	if (FAILED(SERVICE(services, 3, HRESULT (RE_THIS *)(void *, UINT, WPARAM, LPARAM, LRESULT *))(services, WM_USER + 328, 96, 96, &dpi_set))
		|| !dpi_set)
		return 16;
	LONG width = 200, height = 0, ascent = 0;
	SIZEL extent = {0, 0};
	HDC dc = GetDC(NULL);
	HRESULT measured = SERVICE(services, 21, HRESULT (RE_THIS *)(void *, DWORD, HDC, HDC, DVTARGETDEVICE *, DWORD, const SIZEL *, LONG *,
		LONG *, LONG *))(services, DVASPECT_CONTENT, dc, NULL, NULL, TXTNS_FITTOCONTENT, &extent, &width, &height, &ascent);
	ReleaseDC(NULL, dc);
	if (FAILED(measured) || width <= 0 || height <= 0 || ascent <= 0)
		return 5;
	target_table[0] = host_query;
	target_table[1] = target_table[2] = host_count;
	target_table[8] = target_brush;
	target_table[17] = target_fill;
	target_table[29] = target_glyphs;
	target_table[45] = target_clip;
	target_table[46] = target_unclip;
	RECTL bounds = {0, 0, 200, 40};
	RECT update = {0, 0, 200, 40};
	if (FAILED(SERVICE(services, 22, HRESULT (RE_THIS *)(void *, void *, LPCRECTL, LPRECT, LONG))(services, &target, &bounds, &update, 0)))
		return 6;
	if (glyphs != 5 || bad_runs || !fills || clips)
		return 7;
	/* The whole story as a range: its text without the final mark, the client point of its start inside the client area, and the
	   empty range at that point. */
	void *document = NULL, *range = NULL, *hit = NULL, *selection = NULL;
	BSTR text = NULL;
	LONG x = -1, y = -1, at = -1;
	if (FAILED(made->lpVtbl->QueryInterface(made, &iid_text_document2, &document)) || !document)
		return 10;
	if (FAILED(SERVICE(document, 53, HRESULT (STDMETHODCALLTYPE *)(void *, LONG, LONG, void **))(document, tomForward, 0, &range)) || !range)
		return 11;
	if (FAILED(SERVICE(range, 96, HRESULT (STDMETHODCALLTYPE *)(void *, LONG, BSTR *))(range, 0, &text)) || !text || lstrcmpW(text, L"Raven"))
		return 12;
	SysFreeString(text);
	if (FAILED(SERVICE(range, 54, HRESULT (STDMETHODCALLTYPE *)(void *, LONG, LONG *, LONG *))(range, tomStart | tomClientCoord, &x, &y))
		|| x < 0 || x >= client.right || y < 0 || y >= client.bottom)
		return 13;
	if (FAILED(SERVICE(document, 54, HRESULT (STDMETHODCALLTYPE *)(void *, LONG, LONG, LONG, void **))(document, x + 1, y + 1, tomClientCoord, &hit))
		|| !hit || FAILED(SERVICE(hit, 14, HRESULT (STDMETHODCALLTYPE *)(void *, LONG *))(hit, &at)) || at != 0)
		return 14;
	if (FAILED(SERVICE(document, 38, HRESULT (STDMETHODCALLTYPE *)(void *, void **))(document, &selection)) || !selection)
		return 15;
	/* The range's font keeps a cookie through ITextFont2; its paragraph tells its effects, right to left among them, through ITextPara2. */
	void *font = NULL, *para = NULL;
	LONG cookie = 0, effects = -1, known = 0;
	const int font2 = sizeof(ITextFontVtbl) / sizeof(void *), para2 = sizeof(ITextParaVtbl) / sizeof(void *);
	if (FAILED(SERVICE(range, 68 + 5, HRESULT (STDMETHODCALLTYPE *)(void *, void **))(range, &font)) || !font
		|| FAILED(SERVICE(font, font2 + 14, HRESULT (STDMETHODCALLTYPE *)(void *, LONG))(font, 42))
		|| FAILED(SERVICE(font, font2 + 13, HRESULT (STDMETHODCALLTYPE *)(void *, LONG *))(font, &cookie)) || cookie != 42)
		return 17;
	if (FAILED(SERVICE(range, 68 + 11, HRESULT (STDMETHODCALLTYPE *)(void *, void **))(range, &para)) || !para
		|| FAILED(SERVICE(para, para2 + 11, HRESULT (STDMETHODCALLTYPE *)(void *, LONG *, LONG *))(para, &effects, &known))
		|| (effects & PFE_RTLPARA) || !(known & PFE_RTLPARA))
		return 18;
	SERVICE(font, 2, ULONG (STDMETHODCALLTYPE *)(void *))(font);
	SERVICE(para, 2, ULONG (STDMETHODCALLTYPE *)(void *))(para);
	/* Text typed at the end, undoably, tells the host that the text changed and that it can be undone. */
	typedef HRESULT (RE_THIS *send_function)(void *, UINT, WPARAM, LPARAM, LRESULT *);
	LRESULT ignored = 0;
	SERVICE(services, 3, send_function)(services, EM_SETEVENTMASK, 0, ENM_CHANGE, &ignored);
	SERVICE(services, 3, send_function)(services, EM_SETSEL, -1, -1, &ignored);
	SERVICE(services, 3, send_function)(services, EM_REPLACESEL, TRUE, (LPARAM)L"!", &ignored);
	if (!changes || bad_changes)
		return 19;
	void *objects[] = {selection, hit, range, document};
	for (int index = 0; index < 4; index++)
		SERVICE(objects[index], 2, ULONG (STDMETHODCALLTYPE *)(void *))(objects[index]);
	if (FAILED(shutdown(made)))
		return 8;
	SERVICE(services, 2, ULONG (STDMETHODCALLTYPE *)(void *))(services);
	made->lpVtbl->Release(made);
	HMODULE newer = LoadLibraryW(L"msftedit.dll");
	if (!newer || !GetProcAddress(newer, "ShutdownTextServices") || !GetProcAddress(newer, "IID_ITextServices2"))
		return 9;
	return 0;
}
