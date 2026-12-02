/* The direction of a text from its content, through the text analyzer's private interface that the Windows App SDK asks for: the first
   letter of a strong direction decides, an isolate does not count, the paragraph's end stops the search, and a text with no such letter
   reads left to right and is ambiguous. The exit code names the first check that failed. */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwrite.h>

typedef HRESULT (WINAPI *create_function)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);
typedef HRESULT (STDMETHODCALLTYPE *direction_method)(void *, IDWriteTextAnalysisSource *, UINT32, UINT32, DWRITE_READING_DIRECTION *, BOOL *);
static const GUID content_iid = {0xb7e6163e, 0x7f46, 0x43b4, {0x84, 0xb3, 0xe4, 0xe6, 0x24, 0x9c, 0x36, 0x5e}};

static const WCHAR *text;
static HRESULT STDMETHODCALLTYPE source_query(IDWriteTextAnalysisSource *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG STDMETHODCALLTYPE source_ref(IDWriteTextAnalysisSource *self) { return 1; }
static HRESULT STDMETHODCALLTYPE source_text(IDWriteTextAnalysisSource *self, UINT32 at, const WCHAR **out, UINT32 *length)
{
	const UINT32 size = (UINT32)lstrlenW(text);
	*out = at < size ? text + at : NULL;
	*length = at < size ? size - at : 0;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE source_before(IDWriteTextAnalysisSource *self, UINT32 at, const WCHAR **out, UINT32 *length) { *out = NULL; *length = 0; return S_OK; }
static DWRITE_READING_DIRECTION STDMETHODCALLTYPE source_direction(IDWriteTextAnalysisSource *self) { return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT; }
static HRESULT STDMETHODCALLTYPE source_locale(IDWriteTextAnalysisSource *self, UINT32 at, UINT32 *length, const WCHAR **name) { *name = L"en-us"; *length = 1; return S_OK; }
static HRESULT STDMETHODCALLTYPE source_substitution(IDWriteTextAnalysisSource *self, UINT32 at, UINT32 *length, IDWriteNumberSubstitution **out) { *out = NULL; *length = 1; return S_OK; }
static IDWriteTextAnalysisSourceVtbl source_vtbl = {source_query, source_ref, source_ref, source_text, source_before, source_direction, source_locale, source_substitution};
static IDWriteTextAnalysisSource source = {&source_vtbl};

/* Whether the content reads as expected. */
static BOOL reads(void *content, const WCHAR *content_text, DWRITE_READING_DIRECTION expected, BOOL expected_ambiguous)
{
	DWRITE_READING_DIRECTION direction = (DWRITE_READING_DIRECTION)7;
	BOOL ambiguous = 7;
	text = content_text;
	return ((direction_method)(*(void ***)content)[3])(content, &source, 0, (UINT32)lstrlenW(text), &direction, &ambiguous) == S_OK &&
		direction == expected && ambiguous == expected_ambiguous;
}

int raven_entry(void)
{
	create_function create = (create_function)GetProcAddress(LoadLibraryW(L"dwrite.dll"), "DWriteCreateFactory");
	IDWriteFactory *factory = NULL;
	IDWriteTextAnalyzer *analyzer = NULL;
	void *content = NULL;
	if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory)) ||
		FAILED(IDWriteFactory_CreateTextAnalyzer(factory, &analyzer)) || FAILED(IDWriteTextAnalyzer_QueryInterface(analyzer, &content_iid, &content)))
		return 1;
	if (!reads(content, L"12 Raven", DWRITE_READING_DIRECTION_LEFT_TO_RIGHT, FALSE) ||
		!reads(content, L"(\x05e9\x05dc\x05d5\x05dd) a", DWRITE_READING_DIRECTION_RIGHT_TO_LEFT, FALSE))
		return 2;
	if (!reads(content, L"42 + 7!", DWRITE_READING_DIRECTION_LEFT_TO_RIGHT, TRUE) || !reads(content, L"", DWRITE_READING_DIRECTION_LEFT_TO_RIGHT, TRUE))
		return 3;
	/* What an isolate holds is skipped, and a later paragraph does not count. */
	if (!reads(content, L"\x2067\x05d0\x2069 b", DWRITE_READING_DIRECTION_LEFT_TO_RIGHT, FALSE) ||
		!reads(content, L"1\x2029\x05d0", DWRITE_READING_DIRECTION_LEFT_TO_RIGHT, TRUE))
		return 4;
	/* The private interface is a face of the analyzer itself. */
	IUnknown *back = NULL;
	if (FAILED(((HRESULT (STDMETHODCALLTYPE *)(void *, REFIID, void **))(*(void ***)content)[0])(content, &IID_IDWriteTextAnalyzer, (void **)&back)) ||
		back != (IUnknown *)analyzer)
		return 5;
	return 0;
}
