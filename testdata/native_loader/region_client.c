// A region as Windows describes it: GetGeoInfoEx by two-letter code and by number, then Windows.Globalization.GeographicRegion made for
// the user's home region and by code, its codes, names and currencies, and the codes it does not know. The exit code names the first
// check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct object object;
struct object {
	void **table;
};

typedef int (WINAPI *geo_info_ex)(const WCHAR *, DWORD, WCHAR *, int);
typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *activate_method)(object *, object **);
typedef HRESULT (WINAPI *create_method)(object *, HSTRING, object **);
typedef HRESULT (WINAPI *flag_method)(object *, HSTRING, BOOLEAN *);
typedef HRESULT (WINAPI *text_method)(object *, HSTRING *);
typedef HRESULT (WINAPI *object_method)(object *, object **);
typedef HRESULT (WINAPI *size_method)(object *, UINT32 *);
typedef HRESULT (WINAPI *item_method)(object *, UINT32, HSTRING *);

static const GUID activation_iid = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID factory_iid = {0x53425270, 0x77b4, 0x426b, {0x85, 0x9f, 0x81, 0xe1, 0x9d, 0x51, 0x25, 0x46}};
static const GUID statics_iid = {0x29e28974, 0x7ad9, 0x4ef4, {0x87, 0x99, 0xb3, 0xb4, 0x4f, 0xad, 0xec, 0x08}};

/* IGeographicRegion's places, after IInspectable's six. */
enum { CODE = 6, TWO_LETTER, THREE_LETTER, THREE_DIGIT, DISPLAY_NAME, NATIVE_NAME, CURRENCIES };

static HSTRING make(const WCHAR *text)
{
	HSTRING made = NULL;
	WindowsCreateString(text, (UINT32)lstrlenW(text), &made);
	return made;
}

static BOOL equal(HSTRING value, const WCHAR *expected)
{
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(value, &length);
	BOOL same = length == (UINT32)lstrlenW(expected) && CompareStringOrdinal(text, (int)length, expected, -1, FALSE) == CSTR_EQUAL;
	WindowsDeleteString(value);
	return same;
}

static BOOL text_is(object *self, int place, const WCHAR *expected)
{
	HSTRING value = NULL;
	return ((text_method)self->table[place])(self, &value) == S_OK && equal(value, expected);
}

static BOOL geo_is(geo_info_ex info, const WCHAR *name, DWORD type, const WCHAR *expected)
{
	WCHAR text[64];
	const int length = info(name, type, text, ARRAYSIZE(text));
	return length == lstrlenW(expected) + 1 && info(name, type, NULL, 0) == length && !lstrcmpW(text, expected);
}

/* The United States, by every code. */
static BOOL united_states(object *region)
{
	if (!text_is(region, TWO_LETTER, L"US") || !text_is(region, THREE_LETTER, L"USA") || !text_is(region, THREE_DIGIT, L"840") ||
		!text_is(region, DISPLAY_NAME, L"United States") || !text_is(region, NATIVE_NAME, L"United States"))
		return FALSE;
	object *currencies = NULL;
	UINT32 count = 0;
	HSTRING first = NULL;
	if (((object_method)region->table[CURRENCIES])(region, &currencies) != S_OK || ((size_method)currencies->table[7])(currencies, &count) != S_OK ||
		count != 1 || ((item_method)currencies->table[6])(currencies, 0, &first) != S_OK)
		return FALSE;
	((release_method)currencies->table[2])(currencies);
	return equal(first, L"USD");
}

int raven_entry(void)
{
	geo_info_ex info = (geo_info_ex)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetGeoInfoEx");
	if (!info)
		return 1;
	// GEO_ISO2, GEO_ISO3, GEO_FRIENDLYNAME, GEO_ISO_UN_NUMBER, GEO_CURRENCYCODE, GEO_NAME.
	if (!geo_is(info, L"US", 5, L"USA") || !geo_is(info, L"US", 12, L"840") || !geo_is(info, L"US", 15, L"USD") ||
		!geo_is(info, L"US", 8, L"United States") || !geo_is(info, L"840", 4, L"US") || !geo_is(info, L"us", 17, L"US"))
		return 2;
	WCHAR none[8];
	SetLastError(0);
	if (info(L"ZZ", 4, none, ARRAYSIZE(none)) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 3;
	if (FAILED(RoInitialize(RO_INIT_MULTITHREADED)))
		return 4;
	HSTRING name = make(L"Windows.Globalization.GeographicRegion");
	object *factory = NULL, *create = NULL, *statics = NULL, *home = NULL, *region = NULL, *missing = (object *)1;
	if (RoGetActivationFactory(name, &activation_iid, (void **)&factory) != S_OK ||
		((query_method)factory->table[0])(factory, &factory_iid, (void **)&create) != S_OK ||
		((query_method)factory->table[0])(factory, &statics_iid, (void **)&statics) != S_OK)
		return 5;
	// The home region, made without a code, is the user's.
	if (((activate_method)factory->table[6])(factory, &home) != S_OK || !united_states(home) || !text_is(home, CODE, L"US"))
		return 6;
	HSTRING three = make(L"USA"), digits = make(L"840"), unknown = make(L"ZZ");
	if (((create_method)create->table[6])(create, three, &region) != S_OK || !united_states(region))
		return 7;
	((release_method)region->table[2])(region);
	if (((create_method)create->table[6])(create, digits, &region) != S_OK || !united_states(region))
		return 8;
	if (((create_method)create->table[6])(create, unknown, &missing) != E_INVALIDARG || missing)
		return 9;
	BOOLEAN supported = FALSE, unsupported = TRUE;
	if (((flag_method)statics->table[6])(statics, three, &supported) != S_OK || !supported ||
		((flag_method)statics->table[6])(statics, unknown, &unsupported) != S_OK || unsupported)
		return 10;
	((release_method)region->table[2])(region);
	((release_method)home->table[2])(home);
	((release_method)statics->table[2])(statics);
	((release_method)create->table[2])(create);
	((release_method)factory->table[2])(factory);
	WindowsDeleteString(three);
	WindowsDeleteString(digits);
	WindowsDeleteString(unknown);
	WindowsDeleteString(name);
	RoUninitialize();
	return 0;
}
